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

#define LOG_TAG "CameraHal"

#include "GpuProcessor.h"

#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>
#include <android-base/logging.h>
#include <drm_fourcc.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>

namespace gts6lwifi {

namespace {

constexpr EGLTimeKHR kTimeoutNs = 1'000'000'000;

// Up to this many samples in each direction for a pixel of a scaled picture,
// each the average of four pixels of the frame: enough to scale down by 16
constexpr int kMaxTaps = 8;

// A corner of a triangle, as the vertex shader takes it
struct Vertex {
    Point place;     // in the picture, from 0 to 1
    Point position;  // in the frame, in pixels
};

constexpr GLuint kPlaceAttribute = 0;
constexpr GLuint kPositionAttribute = 1;

constexpr char kVertexShader[] = R"(#version 300 es
layout(location = 0) in vec2 place;
layout(location = 1) in vec2 frame_position;
out highp vec2 position;
void main() {
    position = frame_position;
    gl_Position = vec4(place * 2.0 - 1.0, 0.0, 1.0);
}
)";

// What both planes' shaders start with
constexpr char kVersion[] = "#version 300 es\n";
constexpr char kCommonShader[] = R"(
precision highp float;
uniform highp sampler2D frame;
in vec2 position;         // of the plane's pixel in the frame, in pixels
uniform vec2 step_size;   // one pixel of the plane in the frame, in pixels
uniform int taps;         // samples in each direction for a pixel
uniform int radius;       // of the noise reduction, in pixels of the plane
uniform float noise;      // its standard deviation
uniform float sharpness;  // how much of the detail to add
uniform vec3 weights;     // of red, green and blue in the luma
uniform vec4 range;       // luma's scale and offset, chroma's scales

#ifdef TONE_CURVE
uniform highp sampler2D tone_curve;  // one row

float apply_curve(float value, int channel) {
    float size = float(textureSize(tone_curve, 0).x);
    vec2 position = vec2((value * (size - 1.0) + 0.5) / size, 0.5);
    return textureLod(tone_curve, position, 0.0)[channel];
}
#endif

vec3 fetch(vec2 position) {
    vec3 rgb = textureLod(frame, position / vec2(textureSize(frame, 0)), 0.0).rgb;
#ifdef TONE_CURVE
    rgb = vec3(apply_curve(rgb.r, 0), apply_curve(rgb.g, 1), apply_curve(rgb.b, 2));
#endif
    return rgb;
}

// The average over a pixel of the plane
vec3 average(vec2 position) {
    if (taps == 1) return fetch(position);
    vec3 sum = vec3(0.0);
    vec2 spacing = step_size / float(taps);
    vec2 first = position - 0.5 * step_size + 0.5 * spacing;
    for (int y = 0; y < taps; y++) {
        for (int x = 0; x < taps; x++) {
            sum += fetch(first + vec2(x, y) * spacing);
        }
    }
    return sum / float(taps * taps);
}
)";

// Averages the pixel with its neighbours, as far as they differ no more than
// noise does. Then adds the difference from their plain average, which is the
// detail, except for the part that may be noise.
constexpr char kLumaShader[] = R"(
out float value;
void main() {
    float center = dot(average(position), weights);
    float luma = center;
    if (radius > 0 || sharpness > 0.0) {
        int extent = max(radius, 1);
        float tolerance = 2.0 * max(noise, 0.001);
        float similar = 0.0;
        float total = 0.0;
        float plain = 0.0;
        for (int y = -extent; y <= extent; y++) {
            for (int x = -extent; x <= extent; x++) {
                float other = dot(fetch(position + vec2(x, y) * step_size), weights);
                float difference = (other - center) / tolerance;
                float weight = exp(-0.5 * difference * difference);
                similar += weight * other;
                total += weight;
                plain += other;
            }
        }
        plain /= float((2 * extent + 1) * (2 * extent + 1));
        if (radius > 0) luma = similar / total;
        float detail = luma - plain;
        detail = sign(detail) * clamp(abs(detail) - noise, 0.0, 0.1);
        luma = clamp(luma + sharpness * detail, 0.0, 1.0);
    }
    value = luma * range.x + range.y;
}
)";

// The eye sees noise in the colours as blotches, and doesn't miss their
// detail: average the neighbours of similar colour and brightness, more of
// them than for the luma.
constexpr char kChromaShader[] = R"(
out vec2 value;
vec3 convert(vec3 rgb) {
    float luma = dot(rgb, weights);
    return vec3(luma, rgb.b - luma, rgb.r - luma);
}
void main() {
    vec3 center = convert(average(position));
    vec2 chroma = center.yz;
    if (radius > 0) {
        float tolerance = 4.0 * max(noise, 0.001);
        vec2 sum = vec2(0.0);
        float total = 0.0;
        for (int y = -radius; y <= radius; y++) {
            for (int x = -radius; x <= radius; x++) {
                vec3 other = convert(fetch(position + vec2(x, y) * step_size));
                vec3 difference = (other - center) / tolerance;
                float weight = exp(-0.5 * dot(difference, difference));
                sum += weight * other.yz;
                total += weight;
            }
        }
        chroma = sum / total;
    }
    value = chroma * range.zw + 128.0 / 255.0;
}
)";

struct EncodingValues {
    GLfloat weights[3];
    GLfloat range[4];
};

EncodingValues valuesOf(Encoding encoding) {
    switch (encoding) {
        case Encoding::BT601_FULL:
            return {{0.299f, 0.587f, 0.114f}, {1.0f, 0.0f, 1 / 1.772f, 1 / 1.402f}};
        case Encoding::BT709_LIMITED:
            return {{0.2126f, 0.7152f, 0.0722f},
                    {219 / 255.0f, 16 / 255.0f, 224 / 255.0f / 1.8556f, 224 / 255.0f / 1.5748f}};
    }
}

GLuint compileShader(GLenum type, const std::string& source) {
    const GLuint shader = glCreateShader(type);
    const char* text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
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

GLuint linkProgram(const std::string& fragmentSource) {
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

EGLImageKHR importPlane(EGLDisplay display, int fd, Size size, EGLint format, size_t offset,
                        size_t stride) {
    const EGLint attributes[] = {
            EGL_WIDTH,
            size.width,
            EGL_HEIGHT,
            size.height,
            EGL_LINUX_DRM_FOURCC_EXT,
            format,
            EGL_DMA_BUF_PLANE0_FD_EXT,
            fd,
            EGL_DMA_BUF_PLANE0_OFFSET_EXT,
            static_cast<EGLint>(offset),
            EGL_DMA_BUF_PLANE0_PITCH_EXT,
            static_cast<EGLint>(stride),
            EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
            static_cast<EGLint>(DRM_FORMAT_MOD_LINEAR & 0xffffffff),
            EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,
            static_cast<EGLint>(DRM_FORMAT_MOD_LINEAR >> 32),
            EGL_NONE,
    };
    const EGLImageKHR image =
            eglCreateImageKHR(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attributes);
    if (image == EGL_NO_IMAGE_KHR) {
        LOG(ERROR) << "Cannot import " << size.width << "x" << size.height << " with stride "
                   << stride << ": 0x" << std::hex << eglGetError();
    }
    return image;
}

}  // namespace

GpuProcessor::Frame::~Frame() {
    glDeleteTextures(1, &mTexture);
}

GpuProcessor::Picture::~Picture() {
    glDeleteFramebuffers(2, mFramebuffers);
    glDeleteRenderbuffers(2, mRenderbuffers);
}

std::unique_ptr<GpuProcessor> GpuProcessor::create() {
    std::unique_ptr<GpuProcessor> processor(new GpuProcessor());
    if (!processor->initialize()) return nullptr;
    return processor;
}

bool GpuProcessor::initialize() {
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

    if (!linkPrograms("", &mPrograms) ||
        !linkPrograms("#define TONE_CURVE\n", &mToneCurvePrograms)) {
        return false;
    }
    for (const Program& program : mToneCurvePrograms) {
        glUseProgram(program.id);
        glUniform1i(glGetUniformLocation(program.id, "tone_curve"), 1);
    }

    glActiveTexture(GL_TEXTURE1);
    glGenTextures(1, &mToneCurveTexture);
    glBindTexture(GL_TEXTURE_2D, mToneCurveTexture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGB16F, std::tuple_size_v<ToneCurve>, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glActiveTexture(GL_TEXTURE0);

    glGenBuffers(1, &mVertexBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, mVertexBuffer);
    glEnableVertexAttribArray(kPlaceAttribute);
    glVertexAttribPointer(kPlaceAttribute, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                          reinterpret_cast<const void*>(offsetof(Vertex, place)));
    glEnableVertexAttribArray(kPositionAttribute);
    glVertexAttribPointer(kPositionAttribute, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                          reinterpret_cast<const void*>(offsetof(Vertex, position)));

    // The planes take the values as they are. The frame is texture unit 0, the
    // tone curve unit 1.
    glDisable(GL_DITHER);
    return succeeded("initialize");
}

bool GpuProcessor::linkPrograms(const char* options, Programs* programs) {
    const char* const sources[] = {kLumaShader, kChromaShader};
    for (size_t plane = 0; plane < programs->size(); plane++) {
        Program& program = (*programs)[plane];
        program.id = linkProgram(std::string(kVersion) + options + kCommonShader + sources[plane]);
        if (program.id == 0) return false;
        program.step = glGetUniformLocation(program.id, "step_size");
        program.taps = glGetUniformLocation(program.id, "taps");
        program.radius = glGetUniformLocation(program.id, "radius");
        program.noise = glGetUniformLocation(program.id, "noise");
        program.sharpness = glGetUniformLocation(program.id, "sharpness");
        program.weights = glGetUniformLocation(program.id, "weights");
        program.range = glGetUniformLocation(program.id, "range");
    }
    return true;
}

GpuProcessor::~GpuProcessor() {
    if (mDisplay == EGL_NO_DISPLAY) return;
    if (mContext != EGL_NO_CONTEXT) {
        for (const Program& program : mPrograms) glDeleteProgram(program.id);
        for (const Program& program : mToneCurvePrograms) glDeleteProgram(program.id);
        glDeleteTextures(1, &mToneCurveTexture);
        glDeleteBuffers(1, &mVertexBuffer);
        eglMakeCurrent(mDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(mDisplay, mContext);
    }
    eglTerminate(mDisplay);
    eglReleaseThread();
}

std::unique_ptr<GpuProcessor::Frame> GpuProcessor::importFrame(int fd, Size size, size_t stride) {
    const EGLImageKHR image = importPlane(mDisplay, fd, size, DRM_FORMAT_ABGR8888, 0, stride);
    if (image == EGL_NO_IMAGE_KHR) return nullptr;

    std::unique_ptr<Frame> frame(new Frame());
    frame->mSize = size;
    glGenTextures(1, &frame->mTexture);
    glBindTexture(GL_TEXTURE_2D, frame->mTexture);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    eglDestroyImageKHR(mDisplay, image);
    if (!succeeded("importFrame")) return nullptr;
    return frame;
}

bool GpuProcessor::attachPlane(Picture* picture, int plane, int fd, EGLint format, size_t offset,
                               size_t stride) {
    const Size size = {picture->mSize.width >> plane, picture->mSize.height >> plane};
    const EGLImageKHR image = importPlane(mDisplay, fd, size, format, offset, stride);
    if (image == EGL_NO_IMAGE_KHR) return false;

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

std::unique_ptr<GpuProcessor::Picture> GpuProcessor::importPicture(int fd, Size size,
                                                                   const Nv12Layout& layout) {
    std::unique_ptr<Picture> picture(new Picture());
    picture->mSize = size;
    glGenRenderbuffers(2, picture->mRenderbuffers);
    glGenFramebuffers(2, picture->mFramebuffers);
    if (!attachPlane(picture.get(), 0, fd, DRM_FORMAT_R8, layout.lumaOffset, layout.lumaStride) ||
        !attachPlane(picture.get(), 1, fd, DRM_FORMAT_GR88, layout.chromaOffset,
                     layout.chromaStride)) {
        return nullptr;
    }
    return picture;
}

GLsizei GpuProcessor::setTriangles(const Settings& settings) {
    // Two triangles for each field of the grid, or one over the whole picture
    std::array<Vertex, Warp::kColumns * Warp::kRows * 6> vertices;
    size_t count = 0;
    if (settings.warp != nullptr) {
        const Warp& warp = *settings.warp;
        const auto add = [&](int column, int row) {
            vertices[count++] = {{static_cast<float>(column) / Warp::kColumns,
                                  static_cast<float>(row) / Warp::kRows},
                                 warp.at(column, row)};
        };
        for (int row = 0; row < Warp::kRows; row++) {
            for (int column = 0; column < Warp::kColumns; column++) {
                add(column, row);
                add(column + 1, row);
                add(column, row + 1);
                add(column, row + 1);
                add(column + 1, row);
                add(column + 1, row + 1);
            }
        }
    } else {
        const Rect& crop = settings.crop;
        for (const Point place : {Point{0, 0}, Point{2, 0}, Point{0, 2}}) {
            vertices[count++] = {
                    place, {crop.left + place.x * crop.width, crop.top + place.y * crop.height}};
        }
    }

    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(count * sizeof(Vertex)), vertices.data(),
                 GL_STREAM_DRAW);
    return static_cast<GLsizei>(count);
}

bool GpuProcessor::draw(const Frame& frame, const Picture& picture, const Settings& settings) {
    const EncodingValues values = valuesOf(settings.encoding);

    if (settings.toneCurve != nullptr) {
        glActiveTexture(GL_TEXTURE1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(settings.toneCurve->size()),
                        1, GL_RGB, GL_FLOAT, settings.toneCurve->data());
        glActiveTexture(GL_TEXTURE0);
    }
    const Programs& programs = settings.toneCurve != nullptr ? mToneCurvePrograms : mPrograms;

    const GLsizei vertices = setTriangles(settings);
    glBindTexture(GL_TEXTURE_2D, frame.mTexture);
    for (int plane = 0; plane < 2; plane++) {
        const Program& program = programs[plane];
        const Size size = {picture.mSize.width >> plane, picture.mSize.height >> plane};
        const float stepX = settings.crop.width / static_cast<float>(size.width);
        const float stepY = settings.crop.height / static_cast<float>(size.height);
        const float step = std::max(stepX, stepY);
        // The frame's sampler averages two pixels in each direction
        const int taps = std::clamp(static_cast<int>(std::ceil(step / 2 - 0.05f)), 1, kMaxTaps);
        // Averages over more pixels have less noise, and enough detail
        const bool filter = taps == 1;

        glBindFramebuffer(GL_FRAMEBUFFER, picture.mFramebuffers[plane]);
        // What was there need not be loaded
        const GLenum attachment = GL_COLOR_ATTACHMENT0;
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &attachment);
        glViewport(0, 0, size.width, size.height);
        glUseProgram(program.id);
        glUniform2f(program.step, stepX, stepY);
        glUniform1i(program.taps, taps);
        glUniform1i(program.radius, filter ? settings.denoiseRadius : 0);
        glUniform1f(program.noise, settings.noise);
        glUniform1f(program.sharpness, filter ? settings.sharpness : 0);
        glUniform3fv(program.weights, 1, values.weights);
        glUniform4fv(program.range, 1, values.range);
        glDrawArrays(GL_TRIANGLES, 0, vertices);
    }
    return succeeded("draw");
}

bool GpuProcessor::finish() {
    const EGLSyncKHR sync = eglCreateSyncKHR(mDisplay, EGL_SYNC_FENCE_KHR, nullptr);
    if (sync == EGL_NO_SYNC_KHR) {
        glFinish();
        return succeeded("finish");
    }
    const EGLint waited =
            eglClientWaitSyncKHR(mDisplay, sync, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, kTimeoutNs);
    eglDestroySyncKHR(mDisplay, sync);
    if (waited != EGL_CONDITION_SATISFIED_KHR) {
        LOG(ERROR) << "The GPU didn't finish a picture";
        return false;
    }
    return true;
}

}  // namespace gts6lwifi
