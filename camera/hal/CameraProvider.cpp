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

#include "CameraProvider.h"

#include <android-base/logging.h>

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>
#include <vector>

#include "CameraInfo.h"
#include "Status.h"

namespace gts6lwifi {

using ::aidl::android::hardware::camera::common::Status;
using ::aidl::android::hardware::camera::common::VendorTagSection;
using ::aidl::android::hardware::camera::device::ICameraDevice;
using ::aidl::android::hardware::camera::provider::CameraIdAndStreamCombination;
using ::aidl::android::hardware::camera::provider::ConcurrentCameraIdCombination;
using ::aidl::android::hardware::camera::provider::ICameraProviderCallback;
using ndk::ScopedAStatus;

namespace {

using namespace std::chrono_literals;

// The version in it is that of the device's interface
constexpr char kDeviceNamePrefix[] = "device@1.4/internal/";

// The camera subsystem's driver registers its devices once all the sensors'
// drivers are there, which may take until after this service starts
constexpr int kEnumerationAttempts = 10;
constexpr auto kEnumerationInterval = 500ms;

std::vector<std::unique_ptr<CameraInfo>> findCameras(libcamera::CameraManager& manager) {
    std::vector<std::unique_ptr<CameraInfo>> infos;
    for (const std::shared_ptr<libcamera::Camera>& camera : manager.cameras()) {
        if (std::unique_ptr<CameraInfo> info = CameraInfo::create(*camera)) {
            infos.push_back(std::move(info));
        }
    }
    // The largest rear one, the front one, and the others
    std::sort(infos.begin(), infos.end(), [](const auto& a, const auto& b) {
        return a->activeArray().width > b->activeArray().width;
    });
    const auto front =
            std::find_if(infos.begin(), infos.end(), [](const auto& i) { return i->isFront(); });
    const auto rear =
            std::find_if(infos.begin(), infos.end(), [](const auto& i) { return !i->isFront(); });
    if (front < rear && rear != infos.end()) std::rotate(front, rear, rear + 1);
    return infos;
}

}  // namespace

CameraProvider::CameraProvider() {
    std::vector<std::unique_ptr<CameraInfo>> infos;
    for (int attempt = 0; attempt < kEnumerationAttempts && infos.empty(); attempt++) {
        if (attempt > 0) std::this_thread::sleep_for(kEnumerationInterval);
        if (const auto manager = mManager.get()) infos = findCameras(*manager);
    }

    for (size_t i = 0; i < infos.size(); i++) {
        const std::string name = kDeviceNamePrefix + std::to_string(i);
        LOG(INFO) << name << ": " << infos[i]->id();
        mDevices[name] = ndk::SharedRefBase::make<CameraDevice>(std::move(infos[i]), mManager);
    }
    if (mDevices.empty()) LOG(ERROR) << "No cameras";
}

ScopedAStatus CameraProvider::setCallback(
        const std::shared_ptr<ICameraProviderCallback>& callback) {
    // Built-in cameras stay, so there is nothing to call it for
    if (callback == nullptr) return errorStatus(Status::ILLEGAL_ARGUMENT);
    return ScopedAStatus::ok();
}

ScopedAStatus CameraProvider::getVendorTags(std::vector<VendorTagSection>* sections) {
    sections->clear();
    return ScopedAStatus::ok();
}

ScopedAStatus CameraProvider::getCameraIdList(std::vector<std::string>* names) {
    names->clear();
    for (const auto& [name, device] : mDevices) names->push_back(name);
    return ScopedAStatus::ok();
}

ScopedAStatus CameraProvider::getCameraDeviceInterface(const std::string& name,
                                                       std::shared_ptr<ICameraDevice>* device) {
    const auto found = mDevices.find(name);
    if (found == mDevices.end()) return errorStatus(Status::ILLEGAL_ARGUMENT);
    *device = found->second;
    return ScopedAStatus::ok();
}

ScopedAStatus CameraProvider::notifyDeviceStateChange(int64_t) {
    return ScopedAStatus::ok();
}

ScopedAStatus CameraProvider::getConcurrentCameraIds(
        std::vector<ConcurrentCameraIdCombination>* combinations) {
    combinations->clear();
    return ScopedAStatus::ok();
}

ScopedAStatus CameraProvider::isConcurrentStreamCombinationSupported(
        const std::vector<CameraIdAndStreamCombination>&, bool* supported) {
    *supported = false;
    return ScopedAStatus::ok();
}

}  // namespace gts6lwifi
