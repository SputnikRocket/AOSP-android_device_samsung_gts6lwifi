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
#include <libcamera/pixel_format.h>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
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
    // The sensitivity at a gain of 1. The sensors' isn't published.
    static constexpr float kBaseSensitivity = 100;
    // The nodes of the lens shading map
    static constexpr Size kShadingMapSize = {17, 17};

    // Returns nullptr if this isn't one of the tablet's cameras, or libcamera
    // can't process its frames
    static std::unique_ptr<CameraInfo> create(libcamera::Camera& camera);

    // libcamera's name for the camera
    const std::string& id() const { return mId; }
    Size activeArray() const { return mActiveArray; }
    bool isFront() const;
    float aperture() const;
    float focalLength() const;
    int32_t orientation() const;  // ANDROID_SENSOR_ORIENTATION
    // Whether the lens can be focused at a distance
    bool hasFocusDistance() const { return mMinFocusDiopters > 0; }
    // The nearest and the farthest distance, in diopters, that are in focus
    // with the lens focused at one
    std::pair<float, float> focusRange(float diopters) const;

    // Whether it has raw streams, which show all of the pixel array
    bool hasRawFrames() const { return mHasRawFrames; }
    Size pixelArray() const { return mPixelArray; }
    libcamera::PixelFormat rawFormat() const { return mModes.rawFormat; }
    float pixelMicrometers() const;

    // The sensor's lines behind frames of a size
    struct Readout {
        int32_t lines;        // that have pixels
        int32_t frameLength;  // with those in between frames, at the highest rate
    };
    Readout readoutOf(Size frameSize) const;

    // The part of the active array that a request's pictures show
    Rect cropRegion(const CameraMetadata& settings) const;
    // Where a part of the active array is on the sensor, as libcamera takes it
    libcamera::Rectangle toSensor(const Rect& rect) const;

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

    // What libcamera makes of the sensor's modes
    struct Modes {
        std::vector<Size> frameSizes;  // of the RGB frames, the largest last
        libcamera::PixelFormat rawFormat;
    };
    static Modes findModes(libcamera::Camera& camera);

    CameraInfo(const libcamera::Camera& camera, const Module& module, Modes modes);

    void addCapabilities(const libcamera::Camera& camera);
    void addManualSensor(const libcamera::ControlInfoMap& controls);
    void addManualPostProcessing();
    void addRawFrames();
    float hyperfocalDiopters() const;
    void addStreams();
    void addKeys();

    const std::string mId;
    const Module& mModule;
    const Modes mModes;
    const Size mActiveArray;  // the largest of the RGB frames
    const Size mPixelArray;   // the largest raw frame, with the active array in its middle
    const Size mSensorArray;  // all of the sensor's pixels, with both in the middle
    const bool mHasAutofocus;
    const float mMinFocusDiopters;  // 0 without calibrated focus distances
    const bool mHasManualSensor;
    const bool mHasManualPostProcessing;
    const bool mHasRawFrames;
    std::vector<Size> mStreamSizes;  // the largest first
    CameraMetadata mCharacteristics;
};

}  // namespace gts6lwifi
