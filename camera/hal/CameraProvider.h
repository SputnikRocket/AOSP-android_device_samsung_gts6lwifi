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

#include <aidl/android/hardware/camera/provider/BnCameraProvider.h>

#include <map>
#include <memory>
#include <string>

#include "CameraDevice.h"
#include "CameraManager.h"

namespace gts6lwifi {

// The tablet's built-in cameras: the rear one first, then the front one, then
// the rear ultra wide one, which is what apps take cameras 0 and 1 to be
class CameraProvider : public ::aidl::android::hardware::camera::provider::BnCameraProvider {
  public:
    CameraProvider();

    ndk::ScopedAStatus setCallback(
            const std::shared_ptr<
                    ::aidl::android::hardware::camera::provider::ICameraProviderCallback>& callback)
            override;
    ndk::ScopedAStatus getVendorTags(
            std::vector<::aidl::android::hardware::camera::common::VendorTagSection>* sections)
            override;
    ndk::ScopedAStatus getCameraIdList(std::vector<std::string>* names) override;
    ndk::ScopedAStatus getCameraDeviceInterface(
            const std::string& name,
            std::shared_ptr<::aidl::android::hardware::camera::device::ICameraDevice>* device)
            override;
    ndk::ScopedAStatus notifyDeviceStateChange(int64_t state) override;
    ndk::ScopedAStatus getConcurrentCameraIds(
            std::vector<::aidl::android::hardware::camera::provider::ConcurrentCameraIdCombination>*
                    combinations) override;
    ndk::ScopedAStatus isConcurrentStreamCombinationSupported(
            const std::vector<
                    ::aidl::android::hardware::camera::provider::CameraIdAndStreamCombination>&
                    combinations,
            bool* supported) override;

  private:
    // Before the devices, which use it
    CameraManager mManager;
    // By the names that the camera service gets. They don't change.
    std::map<std::string, std::shared_ptr<CameraDevice>> mDevices;
};

}  // namespace gts6lwifi
