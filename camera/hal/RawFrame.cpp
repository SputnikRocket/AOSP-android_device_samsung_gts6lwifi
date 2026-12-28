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

#include "RawFrame.h"

#include <android-base/logging.h>
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>

namespace gts6lwifi {

namespace {

// Each group has the upper 8 bits of its pixels, then the lower 2 of all
constexpr size_t kPixelsPerGroup = 4;
constexpr size_t kBytesPerGroup = 5;

}  // namespace

std::unique_ptr<RawFrame> RawFrame::map(int dmaBuf, Size size, size_t stride) {
    if (size.width % kPixelsPerGroup != 0 ||
        stride < static_cast<size_t>(size.width) / kPixelsPerGroup * kBytesPerGroup) {
        LOG(ERROR) << "Cannot unpack raw frames of " << size.width << "x" << size.height;
        return nullptr;
    }
    const size_t bytes = stride * static_cast<size_t>(size.height);
    void* const data = mmap(nullptr, bytes, PROT_READ, MAP_SHARED, dmaBuf, 0);
    if (data == MAP_FAILED) {
        PLOG(ERROR) << "Cannot map a raw frame";
        return nullptr;
    }
    return std::unique_ptr<RawFrame>(
            new RawFrame(dmaBuf, size, stride, {static_cast<const uint8_t*>(data), bytes}));
}

RawFrame::~RawFrame() {
    munmap(const_cast<uint8_t*>(mData.data()), mData.size());
}

bool RawFrame::synchronize(uint64_t flags) const {
    dma_buf_sync sync = {.flags = flags | DMA_BUF_SYNC_READ};
    // Ordinary shared memory, which tests use, doesn't need it
    if (TEMP_FAILURE_RETRY(ioctl(mDmaBuf, DMA_BUF_IOCTL_SYNC, &sync)) != 0 && errno != ENOTTY) {
        PLOG(ERROR) << "Cannot synchronize a raw frame";
        return false;
    }
    return true;
}

bool RawFrame::unpack(uint8_t* output, size_t outputStride) const {
    if (!synchronize(DMA_BUF_SYNC_START)) return false;

    const size_t groups = static_cast<size_t>(mSize.width) / kPixelsPerGroup;
    for (size_t y = 0; y < static_cast<size_t>(mSize.height); y++) {
        const uint8_t* packed = mData.data() + y * mStride;
        auto* pixels = reinterpret_cast<uint16_t*>(output + y * outputStride);
        for (size_t i = 0; i < groups; i++) {
            const uint32_t low = packed[4];
            pixels[0] = static_cast<uint16_t>(packed[0] << 2 | (low & 3));
            pixels[1] = static_cast<uint16_t>(packed[1] << 2 | (low >> 2 & 3));
            pixels[2] = static_cast<uint16_t>(packed[2] << 2 | (low >> 4 & 3));
            pixels[3] = static_cast<uint16_t>(packed[3] << 2 | low >> 6);
            packed += kBytesPerGroup;
            pixels += kPixelsPerGroup;
        }
    }
    return synchronize(DMA_BUF_SYNC_END);
}

}  // namespace gts6lwifi
