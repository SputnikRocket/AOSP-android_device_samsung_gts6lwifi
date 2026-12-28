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

#pragma once

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/hardware_buffer.h>

#include <memory>

namespace gts6lwifi {

/*
 * Converts RGB pictures with the GPU, through OpenGL ES, to what the video
 * encoder takes: NV12, or P010 with its ten bits per sample.
 *
 * A converter and its pictures belong to the thread that made them, where the
 * converter's context is current, and the pictures have to go first.
 */
class GpuConverter {
  public:
    // The colours of the converted pictures: whose weights of red, green and
    // blue luma has, and whether the samples use all their values
    enum class Matrix { kBt601, kBt709, kBt2020 };
    struct Colors {
        Matrix matrix;
        bool fullRange;
    };

    // A buffer to read from
    class RgbPicture {
      public:
        ~RgbPicture();

      private:
        friend class GpuConverter;
        RgbPicture() = default;

        GLuint mTexture = 0;
        GLsizei mWidth = 0;
        GLsizei mHeight = 0;
    };

    // A buffer to write to, with a framebuffer for each of its planes
    class YuvPicture {
      public:
        ~YuvPicture();

      private:
        friend class GpuConverter;
        YuvPicture() = default;

        GLuint mRenderbuffers[2] = {};
        GLuint mFramebuffers[2] = {};
        GLsizei mWidth = 0;
        GLsizei mHeight = 0;
        bool mTenBits = false;
    };

    // Returns nullptr if the GPU's driver lacks something
    static std::unique_ptr<GpuConverter> create();
    ~GpuConverter();

    // These return nullptr if the buffer isn't of that kind, or the GPU can't
    // use it. The pictures keep the memory, but not the AHardwareBuffer. A
    // buffer to write to has to be linear, and readable by the CPU, for its
    // layout.
    std::unique_ptr<RgbPicture> importRgb(AHardwareBuffer* buffer);
    std::unique_ptr<YuvPicture> importYuv(AHardwareBuffer* buffer);

    // Converts a picture to another of the same size, and waits for the GPU
    bool convert(const RgbPicture& rgb, const YuvPicture& yuv, const Colors& colors);

  private:
    GpuConverter() = default;
    bool initialize();
    bool attachPlane(YuvPicture* picture, int plane, int fd, EGLint format, EGLint offset,
                     EGLint stride);

    EGLDisplay mDisplay = EGL_NO_DISPLAY;
    EGLContext mContext = EGL_NO_CONTEXT;
    // For each plane, with its uniforms' locations
    struct Program {
        GLuint program = 0;
        GLint weights = -1;
        GLint offset = -1;
        GLint unit = -1;
    };
    Program mPrograms[2];
};

}  // namespace gts6lwifi
