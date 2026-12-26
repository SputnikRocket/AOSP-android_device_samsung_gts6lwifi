/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define LOG_TAG "GpuConverter"

#include "GpuConverter.h"

#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>
#include <android-base/logging.h>
#include <drm_fourcc.h>
#include <vndk/hardware_buffer.h>

#include <string>

namespace gts6lwifi {

namespace {

constexpr EGLTimeKHR kTimeoutNs = 1'000'000'000;

// One triangle over the whole picture
constexpr char kVertexShader[] = R"(#version 300 es
void main() {
    vec2 corner = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr char kLumaShader[] = R"(#version 300 es
precision highp float;
uniform highp sampler2D picture;
out float luma;
void main() {
    vec3 rgb = texelFetch(picture, ivec2(gl_FragCoord.xy), 0).rgb;
    luma = dot(rgb, vec3(66.0, 129.0, 25.0) / 256.0) + 16.0 / 255.0;
}
)";

// Samples where four pixels meet, which gives their average
constexpr char kChromaShader[] = R"(#version 300 es
precision highp float;
uniform highp sampler2D picture;
out vec2 chroma;
void main() {
    vec2 position = gl_FragCoord.xy * 2.0 / vec2(textureSize(picture, 0));
    vec3 rgb = textureLod(picture, position, 0.0).rgb;
    chroma = vec2(dot(rgb, vec3(-38.0, -74.0, 112.0) / 256.0),
                  dot(rgb, vec3(112.0, -94.0, -18.0) / 256.0)) + 128.0 / 255.0;
}
)";

GLuint compileShader(GLenum type, const char* source) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (!compiled) {
        char log[512] = "";
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        LOG(ERROR) << "Cannot compile a shader: " << log;
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint linkProgram(const char* fragmentSource) {
    const GLuint vertex = compileShader(GL_VERTEX_SHADER, kVertexShader);
    const GLuint fragment = compileShader(GL_FRAGMENT_SHADER, fragmentSource);
    GLuint program = 0;
    if (vertex != 0 && fragment != 0) {
        program = glCreateProgram();
        glAttachShader(program, vertex);
        glAttachShader(program, fragment);
        glLinkProgram(program);
        GLint linked = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) {
            LOG(ERROR) << "Cannot link a program";
            glDeleteProgram(program);
            program = 0;
        }
    }
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    return program;
}

// The first error since the last call, if any
bool succeeded(const char* what) {
    const GLenum error = glGetError();
    if (error == GL_NO_ERROR) return true;
    LOG(ERROR) << what << ": OpenGL ES error 0x" << std::hex << error;
    while (glGetError() != GL_NO_ERROR) {
    }
    return false;
}

}  // namespace

GpuConverter::RgbPicture::~RgbPicture() {
    glDeleteTextures(1, &mTexture);
}

GpuConverter::Nv12Picture::~Nv12Picture() {
    glDeleteFramebuffers(2, mFramebuffers);
    glDeleteRenderbuffers(2, mRenderbuffers);
}

std::unique_ptr<GpuConverter> GpuConverter::create() {
    std::unique_ptr<GpuConverter> converter(new GpuConverter());
    if (!converter->initialize()) return nullptr;
    return converter;
}

bool GpuConverter::initialize() {
    const EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr)) {
        LOG(ERROR) << "Cannot initialize EGL: 0x" << std::hex << eglGetError();
        return false;
    }
    mDisplay = display;

    // Without a surface, and so without a configuration, as SurfaceFlinger's
    const EGLint attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    mContext = eglCreateContext(mDisplay, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
    if (mContext == EGL_NO_CONTEXT ||
        !eglMakeCurrent(mDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, mContext)) {
        LOG(ERROR) << "Cannot make a context: 0x" << std::hex << eglGetError();
        return false;
    }

    mPrograms[0] = linkProgram(kLumaShader);
    mPrograms[1] = linkProgram(kChromaShader);
    if (mPrograms[0] == 0 || mPrograms[1] == 0) return false;

    // The planes take the values as they are. The samplers are texture unit 0.
    glDisable(GL_DITHER);
    return succeeded("initialize");
}

GpuConverter::~GpuConverter() {
    if (mDisplay == EGL_NO_DISPLAY) return;
    if (mContext != EGL_NO_CONTEXT) {
        for (const GLuint program : mPrograms) glDeleteProgram(program);
        eglMakeCurrent(mDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(mDisplay, mContext);
    }
    eglTerminate(mDisplay);
    eglReleaseThread();
}

std::unique_ptr<GpuConverter::RgbPicture> GpuConverter::importRgb(AHardwareBuffer* buffer) {
    AHardwareBuffer_Desc desc = {};
    AHardwareBuffer_describe(buffer, &desc);

    const EGLImageKHR image = eglCreateImageKHR(mDisplay, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
                                                eglGetNativeClientBufferANDROID(buffer), nullptr);
    if (image == EGL_NO_IMAGE_KHR) {
        LOG(ERROR) << "Cannot import a picture of format " << desc.format << ": 0x" << std::hex
                   << eglGetError();
        return nullptr;
    }

    std::unique_ptr<RgbPicture> picture(new RgbPicture());
    picture->mWidth = static_cast<GLsizei>(desc.width);
    picture->mHeight = static_cast<GLsizei>(desc.height);
    glGenTextures(1, &picture->mTexture);
    glBindTexture(GL_TEXTURE_2D, picture->mTexture);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    eglDestroyImageKHR(mDisplay, image);
    if (!succeeded("importRgb")) return nullptr;
    return picture;
}

bool GpuConverter::attachPlane(Nv12Picture* picture, int plane, int fd, EGLint format,
                               EGLint offset, EGLint stride) {
    const EGLint attributes[] = {
            EGL_WIDTH,
            picture->mWidth >> plane,
            EGL_HEIGHT,
            picture->mHeight >> plane,
            EGL_LINUX_DRM_FOURCC_EXT,
            format,
            EGL_DMA_BUF_PLANE0_FD_EXT,
            fd,
            EGL_DMA_BUF_PLANE0_OFFSET_EXT,
            offset,
            EGL_DMA_BUF_PLANE0_PITCH_EXT,
            stride,
            EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
            static_cast<EGLint>(DRM_FORMAT_MOD_LINEAR & 0xffffffff),
            EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,
            static_cast<EGLint>(DRM_FORMAT_MOD_LINEAR >> 32),
            EGL_NONE,
    };
    const EGLImageKHR image =
            eglCreateImageKHR(mDisplay, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attributes);
    if (image == EGL_NO_IMAGE_KHR) {
        LOG(ERROR) << "Cannot import plane " << plane << ": 0x" << std::hex << eglGetError();
        return false;
    }

    glBindRenderbuffer(GL_RENDERBUFFER, picture->mRenderbuffers[plane]);
    glEGLImageTargetRenderbufferStorageOES(GL_RENDERBUFFER, image);
    glBindFramebuffer(GL_FRAMEBUFFER, picture->mFramebuffers[plane]);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER,
                              picture->mRenderbuffers[plane]);
    eglDestroyImageKHR(mDisplay, image);
    if (!succeeded("attachPlane")) return false;

    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        LOG(ERROR) << "Cannot render to plane " << plane << ": 0x" << std::hex << status;
        return false;
    }
    return true;
}

std::unique_ptr<GpuConverter::Nv12Picture> GpuConverter::importNv12(AHardwareBuffer* buffer) {
    AHardwareBuffer_Desc desc = {};
    AHardwareBuffer_describe(buffer, &desc);
    const native_handle_t* handle = AHardwareBuffer_getNativeHandle(buffer);
    if (handle == nullptr || handle->numFds < 1) return nullptr;

    // Only for the layout: the planes are in one dma-buf, luma first
    AHardwareBuffer_Planes planes = {};
    const int locked = AHardwareBuffer_lockPlanes(buffer, AHARDWAREBUFFER_USAGE_CPU_READ_RARELY, -1,
                                                  nullptr, &planes);
    if (locked != 0) {
        LOG(ERROR) << "Cannot get the layout of a buffer: " << locked;
        return nullptr;
    }
    AHardwareBuffer_unlock(buffer, nullptr);
    const auto* y = static_cast<const uint8_t*>(planes.planes[0].data);
    const auto* u = static_cast<const uint8_t*>(planes.planes[1].data);
    const auto* v = static_cast<const uint8_t*>(planes.planes[2].data);
    if (planes.planeCount != 3 || u <= y || v != u + 1 || planes.planes[1].pixelStride != 2) {
        LOG(ERROR) << "Not an NV12 buffer: format " << desc.format;
        return nullptr;
    }

    std::unique_ptr<Nv12Picture> picture(new Nv12Picture());
    picture->mWidth = static_cast<GLsizei>(desc.width);
    picture->mHeight = static_cast<GLsizei>(desc.height);
    glGenRenderbuffers(2, picture->mRenderbuffers);
    glGenFramebuffers(2, picture->mFramebuffers);
    const int fd = handle->data[0];
    if (!attachPlane(picture.get(), 0, fd, DRM_FORMAT_R8, 0,
                     static_cast<EGLint>(planes.planes[0].rowStride)) ||
        !attachPlane(picture.get(), 1, fd, DRM_FORMAT_GR88, static_cast<EGLint>(u - y),
                     static_cast<EGLint>(planes.planes[1].rowStride))) {
        return nullptr;
    }
    return picture;
}

bool GpuConverter::convert(const RgbPicture& rgb, const Nv12Picture& nv12) {
    if (rgb.mWidth != nv12.mWidth || rgb.mHeight != nv12.mHeight) {
        LOG(ERROR) << "Cannot scale " << rgb.mWidth << "x" << rgb.mHeight << " to " << nv12.mWidth
                   << "x" << nv12.mHeight;
        return false;
    }

    glBindTexture(GL_TEXTURE_2D, rgb.mTexture);
    for (int plane = 0; plane < 2; plane++) {
        glBindFramebuffer(GL_FRAMEBUFFER, nv12.mFramebuffers[plane]);
        // What was there need not be loaded
        const GLenum attachment = GL_COLOR_ATTACHMENT0;
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &attachment);
        glViewport(0, 0, nv12.mWidth >> plane, nv12.mHeight >> plane);
        glUseProgram(mPrograms[plane]);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    // The video encoder's driver doesn't wait for the GPU
    const EGLSyncKHR sync = eglCreateSyncKHR(mDisplay, EGL_SYNC_FENCE_KHR, nullptr);
    if (sync == EGL_NO_SYNC_KHR) {
        glFinish();
    } else {
        const EGLint waited =
                eglClientWaitSyncKHR(mDisplay, sync, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, kTimeoutNs);
        eglDestroySyncKHR(mDisplay, sync);
        if (waited != EGL_CONDITION_SATISFIED_KHR) {
            LOG(ERROR) << "The GPU didn't finish a picture";
            return false;
        }
    }
    return succeeded("convert");
}

}  // namespace gts6lwifi
