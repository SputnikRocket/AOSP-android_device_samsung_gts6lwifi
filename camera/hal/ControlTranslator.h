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

#include <libcamera/controls.h>

#include <array>
#include <cstdint>
#include <optional>

#include "CameraInfo.h"

namespace gts6lwifi {

/*
 * Translates the settings of Android's requests to libcamera's controls, and
 * libcamera's metadata to Android's results, with the state machines that
 * Android has for exposure, white balance and focus.
 *
 * toControls() and toResult() may run on two threads, but each has to see the
 * requests in their order.
 */
class ControlTranslator {
  public:
    // `available` has the controls that the camera takes in its configuration,
    // for frames of a size
    ControlTranslator(const CameraInfo& info, const libcamera::ControlInfoMap& available,
                      Size frameSize);

    // Exposure and focus follow a face, in the active array, if there is one and
    // the settings have no regions
    libcamera::ControlList toControls(const CameraMetadata& settings,
                                      const std::optional<Rect>& face);

    // Adds a frame's values to its settings, which make the result
    void toResult(const libcamera::ControlList& metadata, CameraMetadata* result);
    // The analogue gain of the last frame of toResult()
    float gain() const { return mGain; }

  private:
    // Has libcamera's exposure, or white balance and colours, or focus, follow
    // the settings
    void exposureControls(const CameraMetadata& settings, const std::optional<Rect>& face,
                          libcamera::ControlList* controls) const;
    void colorControls(const CameraMetadata& settings, libcamera::ControlList* controls) const;
    void focusControls(const CameraMetadata& settings, const std::optional<Rect>& face,
                       libcamera::ControlList* controls);
    // The part of the active array that a metering region measures, if any
    std::optional<Rect> meteringRegion(const CameraMetadata& settings, uint32_t tag) const;
    // The part of a rectangle that the zoom shows, if any
    std::optional<Rect> visiblePart(const Rect& rect, const CameraMetadata& settings) const;
    // Sets a control, if the camera has it
    template <typename Control, typename Value>
    void set(libcamera::ControlList* controls, const Control& control, const Value& value) const;

    void focusResult(const libcamera::ControlList& metadata, CameraMetadata* result);
    void colorResult(const libcamera::ControlList& metadata, CameraMetadata* result);
    // What raw frames are developed with
    void rawResult(CameraMetadata* result) const;
    uint8_t exposureState(const CameraMetadata& settings);
    uint8_t whiteBalanceState(const CameraMetadata& settings);
    uint8_t focusState(const CameraMetadata& settings);

    // A value is settled once it hasn't changed much for some frames
    class Settling {
      public:
        void update(float value);
        void restart() { mStableFrames = 0; }
        bool settled() const;

      private:
        float mValue = 0;
        int mStableFrames = 0;
    };

    const CameraInfo& mInfo;
    const libcamera::ControlInfoMap& mAvailable;
    const Size mFrameSize;

    // For toControls()
    std::optional<uint8_t> mFocusMode;

    // For toResult(). libcamera leaves out what it didn't compute for a frame:
    // these are the last ones.
    float mGain = 1;
    std::array<float, 2> mColourGains = {1, 1};  // red and blue
    // From the sensor's RGB, after the gains, to linear sRGB
    std::array<float, 9> mColourMatrix = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    std::vector<float> mShadingMap;  // empty before the first one
    float mFocusDistance = 0;
    int64_t mExposureTimeNs = 0;
    int64_t mFrameDurationNs = 0;
    int32_t mAfState = 0;
    int32_t mAfPauseState = 0;
    uint8_t mResultFocusMode = 0;
    // Whether there was a trigger in this focus mode, not cancelled since
    bool mFocusTriggered = false;
    Settling mExposure;
    Settling mRedGain;
    Settling mBlueGain;
    // The frames since a precapture trigger, if its sequence isn't over
    std::optional<int> mPrecaptureFrames;
};

}  // namespace gts6lwifi
