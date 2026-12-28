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
#include <memory>
#include <span>

#include "Geometry.h"

namespace gts6lwifi {

// One of the camera subsystem's raw frames, mapped for the CPU: 10 bits per
// pixel, packed as they come over MIPI CSI-2
class RawFrame {
  public:
    // Returns nullptr if it can't be mapped. The buffer has to stay.
    static std::unique_ptr<RawFrame> map(int dmaBuf, Size size, size_t stride);
    ~RawFrame();
    RawFrame(const RawFrame&) = delete;
    RawFrame& operator=(const RawFrame&) = delete;

    // Writes the frame as Android's RAW16: 16 bits per pixel, in lines with a
    // stride in bytes
    bool unpack(uint8_t* output, size_t outputStride) const;

  private:
    RawFrame(int dmaBuf, Size size, size_t stride, std::span<const uint8_t> data)
        : mDmaBuf(dmaBuf), mSize(size), mStride(stride), mData(data) {}
    // Around the CPU's access, for the caches
    bool synchronize(uint64_t flags) const;

    const int mDmaBuf;
    const Size mSize;
    const size_t mStride;
    const std::span<const uint8_t> mData;
};

}  // namespace gts6lwifi
