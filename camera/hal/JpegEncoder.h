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

#include <cstddef>
#include <cstdint>
#include <span>

#include "Geometry.h"

namespace gts6lwifi {

// An NV12 picture in the CPU's memory
struct Nv12View {
    const uint8_t* luma = nullptr;
    const uint8_t* chroma = nullptr;
    size_t lumaStride = 0;
    size_t chromaStride = 0;
    Size size;
};

// Compresses a picture, with BT.601 colours in full range, as JFIF has them.
// `exif` is the APP1 segment's content, or empty. Returns the JPEG's size, or 0
// if it failed or doesn't fit.
size_t encodeJpeg(const Nv12View& picture, int quality, std::span<const uint8_t> exif,
                  std::span<uint8_t> jpeg);

}  // namespace gts6lwifi
