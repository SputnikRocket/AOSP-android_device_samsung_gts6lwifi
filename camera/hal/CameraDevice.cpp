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

#include "CameraDevice.h"

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/stringprintf.h>

#include <utility>

#include "Status.h"

namespace gts6lwifi {

using ::aidl::android::hardware::camera::common::CameraResourceCost;
using ::aidl::android::hardware::camera::common::Status;
using ::aidl::android::hardware::camera::device::ICameraDeviceCallback;
using ::aidl::android::hardware::camera::device::ICameraDeviceSession;
using ::aidl::android::hardware::camera::device::ICameraInjectionSession;
using ::aidl::android::hardware::camera::device::RequestTemplate;
using ::aidl::android::hardware::camera::device::StreamConfiguration;
using ndk::ScopedAStatus;

CameraDevice::CameraDevice(std::unique_ptr<const CameraInfo> info, CameraManager& manager)
    : mInfo(std::move(info)), mManager(manager) {}

ScopedAStatus CameraDevice::getCameraCharacteristics(AidlMetadata* characteristics) {
    *characteristics = toAidl(mInfo->characteristics());
    return ScopedAStatus::ok();
}

ScopedAStatus CameraDevice::getPhysicalCameraCharacteristics(const std::string&, AidlMetadata*) {
    // Not a logical camera
    return errorStatus(Status::ILLEGAL_ARGUMENT);
}

ScopedAStatus CameraDevice::getResourceCost(CameraResourceCost* cost) {
    // One camera at a time: each needs most of the memory bandwidth, and of
    // the GPU
    cost->resourceCost = 100;
    return ScopedAStatus::ok();
}

ScopedAStatus CameraDevice::isStreamCombinationSupported(const StreamConfiguration& streams,
                                                         bool* supported) {
    *supported = mInfo->isSupported(streams);
    return ScopedAStatus::ok();
}

ScopedAStatus CameraDevice::isStreamCombinationWithSettingsSupported(
        const StreamConfiguration& streams, bool* supported) {
    *supported = mInfo->isSupported(streams);
    return ScopedAStatus::ok();
}

ScopedAStatus CameraDevice::constructDefaultRequestSettings(RequestTemplate type,
                                                            AidlMetadata* settings) {
    *settings = toAidl(mInfo->defaultSettings(type));
    if (settings->metadata.empty()) return errorStatus(Status::ILLEGAL_ARGUMENT);
    return ScopedAStatus::ok();
}

ScopedAStatus CameraDevice::getSessionCharacteristics(const StreamConfiguration& configuration,
                                                      AidlMetadata* characteristics) {
    if (!mInfo->isSupported(configuration)) return errorStatus(Status::ILLEGAL_ARGUMENT);

    // The same for all sessions
    CameraMetadata zoom;
    const float maxZoom = CameraInfo::kMaxZoom;
    const float zoomRange[] = {1.0f, maxZoom};
    zoom.update(ANDROID_SCALER_AVAILABLE_MAX_DIGITAL_ZOOM, &maxZoom, 1);
    zoom.update(ANDROID_CONTROL_ZOOM_RATIO_RANGE, zoomRange, 2);
    *characteristics = toAidl(zoom);
    return ScopedAStatus::ok();
}

ScopedAStatus CameraDevice::open(const std::shared_ptr<ICameraDeviceCallback>& callback,
                                 std::shared_ptr<ICameraDeviceSession>* session) {
    if (callback == nullptr) return errorStatus(Status::ILLEGAL_ARGUMENT);

    std::lock_guard lock(mLock);
    if (const auto current = mSession.lock(); current && !current->isClosed()) {
        LOG(ERROR) << mInfo->id() << ": already open";
        return errorStatus(Status::CAMERA_IN_USE);
    }
    // The last session may still be stopping the camera, on another thread: a
    // client that died or dropped its session doesn't wait for that
    if (mReleased.valid()) mReleased.wait();

    auto created = CameraSession::create(*mInfo, mManager.get(), callback);
    if (!created) return errorStatus(Status::INTERNAL_ERROR);
    mReleased = created->released();
    mSession = created;
    *session = std::move(created);
    return ScopedAStatus::ok();
}

ScopedAStatus CameraDevice::openInjectionSession(const std::shared_ptr<ICameraDeviceCallback>&,
                                                 std::shared_ptr<ICameraInjectionSession>*) {
    return errorStatus(Status::OPERATION_NOT_SUPPORTED);
}

ScopedAStatus CameraDevice::warmUp() {
    return ScopedAStatus::ok();
}

ScopedAStatus CameraDevice::setTorchMode(bool) {
    return errorStatus(Status::OPERATION_NOT_SUPPORTED);
}

ScopedAStatus CameraDevice::turnOnTorchWithStrengthLevel(int32_t) {
    return errorStatus(Status::OPERATION_NOT_SUPPORTED);
}

ScopedAStatus CameraDevice::getTorchStrengthLevel(int32_t*) {
    return errorStatus(Status::OPERATION_NOT_SUPPORTED);
}

binder_status_t CameraDevice::dump(int fd, const char**, uint32_t) {
    std::shared_ptr<CameraSession> session;
    {
        std::lock_guard lock(mLock);
        session = mSession.lock();
    }
    const Size array = mInfo->activeArray();
    const bool open = session && !session->isClosed();
    const std::string text =
            ::android::base::StringPrintf("%s: %dx%d, %s\n", mInfo->id().c_str(), array.width,
                                          array.height, open ? "open" : "closed");
    if (!::android::base::WriteStringToFd(text, fd)) return STATUS_UNKNOWN_ERROR;
    mInfo->characteristics().dump(fd, /*verbosity=*/2, /*indentation=*/2);
    return STATUS_OK;
}

}  // namespace gts6lwifi
