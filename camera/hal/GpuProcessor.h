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

#include <array>
#include <memory>

#include "Geometry.h"

namespace gts6lwifi {

// Where the planes of a linear NV12 buffer are in its dma-buf
struct Nv12Layout {
    size_t lumaOffset = 0;
    size_t lumaStride = 0;
    size_t chromaOffset = 0;
    size_t chromaStride = 0;
};

enum class Encoding {
    BT601_FULL,     // JFIF's: photos, and what apps get by default
    BT709_LIMITED,  // HD video's
};

// A tone curve in place of the frame's own: the red, green and blue to show for
// each of its values
using ToneCurve = std::array<std::array<float, 3>, 256>;

/*
 * Makes the NV12 pictures of Android's streams from libcamera's RGB frames
 * with the GPU, through OpenGL ES: crops, scales, reduces noise and sharpens.
 *
 * A processor, its frames and its pictures belong to the thread that made
 * them, where the processor's context is current, and the frames and pictures
 * have to go first.
 */
class GpuProcessor {
  public:
    // A buffer to read from
    class Frame {
      public:
        ~Frame();

      private:
        friend class GpuProcessor;
        Frame() = default;

        GLuint mTexture = 0;
        Size mSize;
    };

    // A buffer to write to, with a framebuffer for each of its planes
    class Picture {
      public:
        ~Picture();

      private:
        friend class GpuProcessor;
        Picture() = default;

        GLuint mRenderbuffers[2] = {};
        GLuint mFramebuffers[2] = {};
        Size mSize;
    };

    struct Settings {
        Rect crop;  // in pixels of the frame
        // What the picture shows in place of the crop, which is about as large
        const Warp* warp = nullptr;
        Encoding encoding = Encoding::BT601_FULL;
        // The noise's standard deviation in the frame, of 1.0
        float noise = 0;
        // How far, in pixels, the noise reduction looks: 0 for none
        int denoiseRadius = 0;
        // How much of the detail to add, 0 for none
        float sharpness = 0;
        // In place of the frame's own, if there is one
        const ToneCurve* toneCurve = nullptr;
    };

    // Returns nullptr if the GPU's driver lacks something
    static std::unique_ptr<GpuProcessor> create();
    ~GpuProcessor();

    // These return nullptr if the GPU can't use the buffer. They don't keep
    // the file descriptor.
    std::unique_ptr<Frame> importFrame(int fd, Size size, size_t stride);
    std::unique_ptr<Picture> importPicture(int fd, Size size, const Nv12Layout& layout);

    // Has the GPU draw a picture
    bool draw(const Frame& frame, const Picture& picture, const Settings& settings);
    // Waits for the GPU to finish everything that it had to draw
    bool finish();

  private:
    struct Program {
        GLuint id = 0;
        GLint step = -1;
        GLint taps = -1;
        GLint radius = -1;
        GLint noise = -1;
        GLint sharpness = -1;
        GLint weights = -1;
        GLint range = -1;
    };
    using Programs = std::array<Program, 2>;  // one for each plane

    GpuProcessor() = default;
    bool initialize();
    static bool linkPrograms(const char* options, Programs* programs);
    // Gives the vertex shader the triangles to draw. Returns how many vertices.
    static GLsizei setTriangles(const Settings& settings);
    bool attachPlane(Picture* picture, int plane, int fd, EGLint format, size_t offset,
                     size_t stride);

    EGLDisplay mDisplay = EGL_NO_DISPLAY;
    EGLContext mContext = EGL_NO_CONTEXT;
    Programs mPrograms;
    // The same with a tone curve, which takes another texture access for each
    // of the frame
    Programs mToneCurvePrograms;
    GLuint mToneCurveTexture = 0;
    GLuint mVertexBuffer = 0;
};

}  // namespace gts6lwifi
