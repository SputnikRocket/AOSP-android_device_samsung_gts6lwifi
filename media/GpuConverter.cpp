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

#include <array>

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

// Both work out the samples' values, as integers, and scale them to what the
// plane's format has for them. The weights are red's, green's and blue's in Y,
// Cb and Cr.
constexpr char kLumaShader[] = R"(#version 300 es
precision highp float;
uniform highp sampler2D picture;
uniform mat3 weights;
uniform float offset;
uniform float unit;
out float luma;
void main() {
    vec3 rgb = texelFetch(picture, ivec2(gl_FragCoord.xy), 0).rgb;
    luma = floor(dot(rgb, weights[0]) + offset + 0.5) * unit;
}
)";

// Samples where four pixels meet, which gives their average
constexpr char kChromaShader[] = R"(#version 300 es
precision highp float;
uniform highp sampler2D picture;
uniform mat3 weights;
uniform float offset;
uniform float unit;
out vec2 chroma;
void main() {
    vec2 position = gl_FragCoord.xy * 2.0 / vec2(textureSize(picture, 0));
    vec3 rgb = textureLod(picture, position, 0.0).rgb;
    vec2 value = vec2(dot(rgb, weights[1]), dot(rgb, weights[2]));
    chroma = floor(clamp(value + offset + 0.5, 0.0, 2.0 * offset - 1.0)) * unit;
}
)";

// How RGB from 0 to 1 becomes the samples' values
struct Conversion {
    std::array<GLfloat, 9> weights;
    std::array<GLfloat, 2> offsets;  // of luma and of chroma
};

// As ITU-T H.273 has it, from the weights of red and blue
Conversion makeConversion(const GpuConverter::Colors& colors, bool tenBits) {
    float red = 0, blue = 0;
    switch (colors.matrix) {
        case GpuConverter::Matrix::kBt601:
            red = 0.299f;
            blue = 0.114f;
            break;
        case GpuConverter::Matrix::kBt709:
            red = 0.2126f;
            blue = 0.0722f;
            break;
        case GpuConverter::Matrix::kBt2020:
            red = 0.2627f;
            blue = 0.0593f;
            break;
    }
    const float green = 1 - red - blue;
    const float steps = tenBits ? 4 : 1;  // for one of eight bits
    const float full = tenBits ? 1023 : 255;
    const float luma = colors.fullRange ? full : 219 * steps;
    const float chroma = (colors.fullRange ? full : 224 * steps) / 2;
    const float cb = chroma / (1 - blue);
    const float cr = chroma / (1 - red);
    return {
            .weights = {luma * red, luma * green, luma * blue,  // Y
                        -cb * red, -cb * green, chroma,         // Cb
                        chroma, -cr * green, -cr * blue},       // Cr
            .offsets = {colors.fullRange ? 0 : 16 * steps, 128 * steps},
    };
}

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

GpuConverter::YuvPicture::~YuvPicture() {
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

    mPrograms[0].program = linkProgram(kLumaShader);
    mPrograms[1].program = linkProgram(kChromaShader);
    for (Program& plane : mPrograms) {
        if (plane.program == 0) return false;
        plane.weights = glGetUniformLocation(plane.program, "weights");
        plane.offset = glGetUniformLocation(plane.program, "offset");
        plane.unit = glGetUniformLocation(plane.program, "unit");
    }

    // The planes take the values as they are. The samplers are texture unit 0.
    glDisable(GL_DITHER);
    return succeeded("initialize");
}

GpuConverter::~GpuConverter() {
    if (mDisplay == EGL_NO_DISPLAY) return;
    if (mContext != EGL_NO_CONTEXT) {
        for (const Program& plane : mPrograms) glDeleteProgram(plane.program);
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

bool GpuConverter::attachPlane(YuvPicture* picture, int plane, int fd, EGLint format, EGLint offset,
                               EGLint stride) {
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

std::unique_ptr<GpuConverter::YuvPicture> GpuConverter::importYuv(AHardwareBuffer* buffer) {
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
    const bool tenBits = desc.format == AHARDWAREBUFFER_FORMAT_YCbCr_P010;
    const uint32_t sampleSize = tenBits ? 2 : 1;
    if (planes.planeCount != 3 || u <= y || v != u + sampleSize ||
        planes.planes[1].pixelStride != 2 * sampleSize) {
        LOG(ERROR) << "Not an NV12 or P010 buffer: format " << desc.format;
        return nullptr;
    }

    std::unique_ptr<YuvPicture> picture(new YuvPicture());
    picture->mWidth = static_cast<GLsizei>(desc.width);
    picture->mHeight = static_cast<GLsizei>(desc.height);
    picture->mTenBits = tenBits;
    glGenRenderbuffers(2, picture->mRenderbuffers);
    glGenFramebuffers(2, picture->mFramebuffers);
    const int fd = handle->data[0];
    if (!attachPlane(picture.get(), 0, fd, tenBits ? DRM_FORMAT_R16 : DRM_FORMAT_R8, 0,
                     static_cast<EGLint>(planes.planes[0].rowStride)) ||
        !attachPlane(picture.get(), 1, fd, tenBits ? DRM_FORMAT_GR1616 : DRM_FORMAT_GR88,
                     static_cast<EGLint>(u - y), static_cast<EGLint>(planes.planes[1].rowStride))) {
        return nullptr;
    }
    return picture;
}

bool GpuConverter::convert(const RgbPicture& rgb, const YuvPicture& yuv, const Colors& colors) {
    if (rgb.mWidth != yuv.mWidth || rgb.mHeight != yuv.mHeight) {
        LOG(ERROR) << "Cannot scale " << rgb.mWidth << "x" << rgb.mHeight << " to " << yuv.mWidth
                   << "x" << yuv.mHeight;
        return false;
    }

    const Conversion conversion = makeConversion(colors, yuv.mTenBits);
    // P010 has its ten bits at the top of sixteen
    const GLfloat unit = yuv.mTenBits ? 64 / 65535.0f : 1 / 255.0f;
    glBindTexture(GL_TEXTURE_2D, rgb.mTexture);
    for (int plane = 0; plane < 2; plane++) {
        glBindFramebuffer(GL_FRAMEBUFFER, yuv.mFramebuffers[plane]);
        // What was there need not be loaded
        const GLenum attachment = GL_COLOR_ATTACHMENT0;
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &attachment);
        glViewport(0, 0, yuv.mWidth >> plane, yuv.mHeight >> plane);
        glUseProgram(mPrograms[plane].program);
        glUniformMatrix3fv(mPrograms[plane].weights, 1, GL_FALSE, conversion.weights.data());
        glUniform1f(mPrograms[plane].offset, conversion.offsets[plane]);
        glUniform1f(mPrograms[plane].unit, unit);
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
