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

#include <aidl/android/hardware/common/NativeHandle.h>
#include <android/hardware_buffer.h>
#include <cutils/native_handle.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>

#include "Geometry.h"
#include "GpuProcessor.h"
#include "JpegEncoder.h"

namespace gts6lwifi {

// A graphics buffer: one of a stream, or one of this HAL's own. The CPU's
// access has to wait for the buffer's fences first.
class GrallocBuffer {
  public:
    using NativeHandle = ::aidl::android::hardware::common::NativeHandle;

    // These return nullptr if they fail
    static std::shared_ptr<GrallocBuffer> import(const NativeHandle& handle);
    static std::shared_ptr<GrallocBuffer> allocateNv12(Size size);
    ~GrallocBuffer();

    // Runs `use` with the content of an NV12 buffer, to read
    template <typename F>
    bool readNv12(Size size, F use) {
        const std::optional<Nv12View> view = lockNv12(size);
        if (!view) return false;
        use(*view);
        unlock();
        return true;
    }

    // Runs `use` with the content of a BLOB buffer, to write
    template <typename F>
    bool writeBlob(size_t size, F use) {
        uint8_t* const data = lockBlob(size);
        if (data == nullptr) return false;
        use(std::span(data, size));
        unlock();
        return true;
    }

    // Runs `use` with the lines of a RAW16 buffer, to write, and their stride
    // in bytes. Returns what it does.
    template <typename F>
    bool writeRaw16(Size size, F use) {
        size_t stride = 0;
        uint8_t* const data = lockRaw16(size, &stride);
        if (data == nullptr) return false;
        const bool succeeded = use(data, stride);
        unlock();
        return succeeded;
    }

    // The buffer for the GPU, which imports it the first time. The caller has
    // to release it, on the processor's thread, before the processor goes.
    GpuProcessor::Picture* picture(GpuProcessor& processor, Size size);
    void releasePicture() { mPicture.reset(); }

  private:
    GrallocBuffer() = default;
    std::optional<Nv12View> lockNv12(Size size);
    uint8_t* lockBlob(size_t size);
    uint8_t* lockRaw16(Size size, size_t* stride);
    void unlock();

    buffer_handle_t mHandle = nullptr;
    // The owner of the handle, unless it was imported
    AHardwareBuffer* mHardwareBuffer = nullptr;
    std::unique_ptr<GpuProcessor::Picture> mPicture;
};

}  // namespace gts6lwifi
