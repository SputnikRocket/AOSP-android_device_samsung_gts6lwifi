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
 * Converts RGB pictures to NV12 with the GPU, through OpenGL ES, in limited
 * range: as BT.601 up to 720x576, and BT.709 above. The encoded video doesn't
 * say which, and this is what Android's decoders and most others take it for.
 *
 * A converter and its pictures belong to the thread that made them, where the
 * converter's context is current, and the pictures have to go first.
 */
class GpuConverter {
  public:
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
    class Nv12Picture {
      public:
        ~Nv12Picture();

      private:
        friend class GpuConverter;
        Nv12Picture() = default;

        GLuint mRenderbuffers[2] = {};
        GLuint mFramebuffers[2] = {};
        GLsizei mWidth = 0;
        GLsizei mHeight = 0;
    };

    // Returns nullptr if the GPU's driver lacks something
    static std::unique_ptr<GpuConverter> create();
    ~GpuConverter();

    // These return nullptr if the buffer isn't of that kind, or the GPU can't
    // use it. The pictures keep the memory, but not the AHardwareBuffer. An
    // NV12 buffer has to be linear, and readable by the CPU, for its layout.
    std::unique_ptr<RgbPicture> importRgb(AHardwareBuffer* buffer);
    std::unique_ptr<Nv12Picture> importNv12(AHardwareBuffer* buffer);

    // Converts a picture to another of the same size, and waits for the GPU
    bool convert(const RgbPicture& rgb, const Nv12Picture& nv12);

  private:
    GpuConverter() = default;
    bool initialize();
    bool attachPlane(Nv12Picture* picture, int plane, int fd, EGLint format, EGLint offset,
                     EGLint stride);

    EGLDisplay mDisplay = EGL_NO_DISPLAY;
    EGLContext mContext = EGL_NO_CONTEXT;
    GLuint mPrograms[2] = {};  // for each plane
    GLint mWeights[2] = {};    // their uniforms' locations
};

}  // namespace gts6lwifi
