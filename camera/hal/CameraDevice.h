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

#include <aidl/android/hardware/camera/device/BnCameraDevice.h>
#include <android-base/thread_annotations.h>

#include <future>
#include <memory>
#include <mutex>

#include "CameraInfo.h"
#include "CameraManager.h"
#include "CameraSession.h"

namespace gts6lwifi {

class CameraDevice : public ::aidl::android::hardware::camera::device::BnCameraDevice {
  public:
    // The manager has to outlive the device
    CameraDevice(std::unique_ptr<const CameraInfo> info, CameraManager& manager);

    ndk::ScopedAStatus getCameraCharacteristics(AidlMetadata* characteristics) override;
    ndk::ScopedAStatus getPhysicalCameraCharacteristics(const std::string& physicalCameraId,
                                                        AidlMetadata* characteristics) override;
    ndk::ScopedAStatus getResourceCost(
            ::aidl::android::hardware::camera::common::CameraResourceCost* cost) override;
    ndk::ScopedAStatus isStreamCombinationSupported(
            const ::aidl::android::hardware::camera::device::StreamConfiguration& streams,
            bool* supported) override;
    ndk::ScopedAStatus isStreamCombinationWithSettingsSupported(
            const ::aidl::android::hardware::camera::device::StreamConfiguration& streams,
            bool* supported) override;
    ndk::ScopedAStatus constructDefaultRequestSettings(
            ::aidl::android::hardware::camera::device::RequestTemplate type,
            AidlMetadata* settings) override;
    ndk::ScopedAStatus getSessionCharacteristics(
            const ::aidl::android::hardware::camera::device::StreamConfiguration& configuration,
            AidlMetadata* characteristics) override;
    ndk::ScopedAStatus open(
            const std::shared_ptr<::aidl::android::hardware::camera::device::ICameraDeviceCallback>&
                    callback,
            std::shared_ptr<::aidl::android::hardware::camera::device::ICameraDeviceSession>*
                    session) override;
    ndk::ScopedAStatus openInjectionSession(
            const std::shared_ptr<::aidl::android::hardware::camera::device::ICameraDeviceCallback>&
                    callback,
            std::shared_ptr<::aidl::android::hardware::camera::device::ICameraInjectionSession>*
                    session) override;
    ndk::ScopedAStatus warmUp() override;

    // The tablet has no flash
    ndk::ScopedAStatus setTorchMode(bool on) override;
    ndk::ScopedAStatus turnOnTorchWithStrengthLevel(int32_t strength) override;
    ndk::ScopedAStatus getTorchStrengthLevel(int32_t* strength) override;

    binder_status_t dump(int fd, const char** args, uint32_t numArgs) override;

  private:
    const std::unique_ptr<const CameraInfo> mInfo;
    CameraManager& mManager;

    std::mutex mLock;
    std::weak_ptr<CameraSession> mSession GUARDED_BY(mLock);
    std::future<void> mReleased GUARDED_BY(mLock);
};

}  // namespace gts6lwifi
