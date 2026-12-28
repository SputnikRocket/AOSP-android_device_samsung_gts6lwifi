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

#include "GrallocBuffer.h"

#include <HandleImporter.h>
#include <aidlcommonsupport/NativeHandle.h>
#include <android-base/logging.h>
#include <hardware/gralloc.h>
#include <unistd.h>
#include <vndk/hardware_buffer.h>

namespace gts6lwifi {

namespace {

using ::android::hardware::camera::common::helper::HandleImporter;

HandleImporter& importer() {
    static HandleImporter instance;
    return instance;
}

}  // namespace

std::shared_ptr<GrallocBuffer> GrallocBuffer::import(const NativeHandle& handle) {
    // With the caller's file descriptors, of which the importer keeps copies
    native_handle_t* const original = ::android::makeFromAidl(handle);
    if (original == nullptr) return nullptr;
    buffer_handle_t imported = original;
    const bool succeeded = importer().importBuffer(imported);
    native_handle_delete(original);
    if (!succeeded || imported == nullptr) {
        LOG(ERROR) << "Cannot import a stream's buffer";
        return nullptr;
    }

    std::shared_ptr<GrallocBuffer> buffer(new GrallocBuffer());
    buffer->mHandle = imported;
    return buffer;
}

std::shared_ptr<GrallocBuffer> GrallocBuffer::allocateNv12(Size size) {
    AHardwareBuffer_Desc description = {};
    description.width = static_cast<uint32_t>(size.width);
    description.height = static_cast<uint32_t>(size.height);
    description.layers = 1;
    description.format = AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420;
    // The video encoder's usage makes it NV12, and the CPU's linear
    description.usage = AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_VIDEO_ENCODE;

    std::shared_ptr<GrallocBuffer> buffer(new GrallocBuffer());
    if (AHardwareBuffer_allocate(&description, &buffer->mHardwareBuffer) != 0) {
        LOG(ERROR) << "Cannot allocate a buffer of " << size.width << "x" << size.height;
        return nullptr;
    }
    buffer->mHandle = AHardwareBuffer_getNativeHandle(buffer->mHardwareBuffer);
    return buffer;
}

GrallocBuffer::~GrallocBuffer() {
    if (mHardwareBuffer != nullptr) {
        AHardwareBuffer_release(mHardwareBuffer);
    } else if (mHandle != nullptr) {
        importer().freeBuffer(mHandle);
    }
}

std::optional<Nv12View> GrallocBuffer::lockNv12(Size size) {
    const android_ycbcr planes = importer().lockYCbCr(mHandle, GRALLOC_USAGE_SW_READ_OFTEN,
                                                      ::android::Rect(size.width, size.height));
    if (planes.y == nullptr || planes.cb == nullptr) return std::nullopt;

    const auto* luma = static_cast<const uint8_t*>(planes.y);
    const auto* chroma = static_cast<const uint8_t*>(planes.cb);
    if (planes.chroma_step != 2 || planes.cr != chroma + 1 || chroma <= luma) {
        LOG(ERROR) << "Not an NV12 buffer";
        unlock();
        return std::nullopt;
    }
    return Nv12View{luma, chroma, planes.ystride, planes.cstride, size};
}

uint8_t* GrallocBuffer::lockBlob(size_t size) {
    return static_cast<uint8_t*>(importer().lock(mHandle, GRALLOC_USAGE_SW_WRITE_OFTEN, size));
}

uint8_t* GrallocBuffer::lockRaw16(Size size, size_t* stride) {
    uint32_t bytes = 0;
    if (importer().getMonoPlanarStrideBytes(mHandle, &bytes) != ::android::OK ||
        bytes < static_cast<size_t>(size.width) * sizeof(uint16_t)) {
        LOG(ERROR) << "Not a RAW16 buffer of " << size.width << "x" << size.height;
        return nullptr;
    }
    *stride = bytes;
    return static_cast<uint8_t*>(importer().lock(mHandle, GRALLOC_USAGE_SW_WRITE_OFTEN,
                                                 ::android::Rect(size.width, size.height)));
}

void GrallocBuffer::unlock() {
    const int fence = importer().unlock(mHandle);
    if (fence >= 0) close(fence);
}

GpuProcessor::Picture* GrallocBuffer::picture(GpuProcessor& processor, Size size) {
    if (mPicture) return mPicture.get();

    // Only for the layout: the planes are in one dma-buf, luma first
    Nv12Layout layout;
    const bool locked = readNv12(size, [&layout](const Nv12View& view) {
        layout.lumaStride = view.lumaStride;
        layout.chromaOffset = static_cast<size_t>(view.chroma - view.luma);
        layout.chromaStride = view.chromaStride;
    });
    if (!locked || mHandle->numFds < 1) return nullptr;
    mPicture = processor.importPicture(mHandle->data[0], size, layout);
    return mPicture.get();
}

}  // namespace gts6lwifi
