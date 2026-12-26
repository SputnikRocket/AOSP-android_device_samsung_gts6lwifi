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

#include <CameraMetadata.h>
#include <aidl/android/hardware/camera/device/CameraMetadata.h>
#include <aidl/android/hardware/camera/device/RequestTemplate.h>
#include <aidl/android/hardware/camera/device/StreamConfiguration.h>
#include <libcamera/camera.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Geometry.h"

namespace gts6lwifi {

using ::android::hardware::camera::common::helper::CameraMetadata;
using AidlMetadata = ::aidl::android::hardware::camera::device::CameraMetadata;

AidlMetadata toAidl(const CameraMetadata& metadata);
// Empty if the metadata is, or is malformed
CameraMetadata fromAidl(const std::vector<uint8_t>& metadata);

// What a camera can do, as Android's camera characteristics, and the settings
// and streams that follow from it
class CameraInfo {
  public:
    using RequestTemplate = ::aidl::android::hardware::camera::device::RequestTemplate;
    using Stream = ::aidl::android::hardware::camera::device::Stream;
    using StreamConfiguration = ::aidl::android::hardware::camera::device::StreamConfiguration;

    static constexpr float kMaxZoom = 4.0f;
    // As many requests as libcamera's simple pipeline handler works on at once
    static constexpr int32_t kPipelineDepth = 4;
    // Steps of the exposure compensation for each stop
    static constexpr int32_t kExposureStepsPerStop = 3;

    // Returns nullptr if this isn't one of the tablet's cameras, or libcamera
    // can't process its frames
    static std::unique_ptr<CameraInfo> create(libcamera::Camera& camera);

    // libcamera's name for the camera
    const std::string& id() const { return mId; }
    Size activeArray() const { return mActiveArray; }
    bool isFront() const;
    float aperture() const;
    float focalLength() const;

    const CameraMetadata& characteristics() const { return mCharacteristics; }
    // Empty if there is no such template
    CameraMetadata defaultSettings(RequestTemplate type) const;

    // Whether a session can have these streams, with these session parameters
    bool isSupported(const StreamConfiguration& configuration) const;
    // The size of libcamera's frames for a session
    Size frameSizeFor(const std::vector<Stream>& streams) const;

  private:
    // What libcamera doesn't know about a camera
    struct Module;
    static const Module kModules[];

    CameraInfo(const libcamera::Camera& camera, const Module& module, std::vector<Size> frameSizes);

    void addCapabilities(const libcamera::Camera& camera);
    void addStreams();
    void addKeys();

    const std::string mId;
    const Module& mModule;
    const std::vector<Size> mFrameSizes;  // one for each sensor mode, the largest last
    const Size mActiveArray;              // the largest of them
    const bool mHasAutofocus;
    std::vector<Size> mStreamSizes;  // the largest first
    CameraMetadata mCharacteristics;
};

}  // namespace gts6lwifi
