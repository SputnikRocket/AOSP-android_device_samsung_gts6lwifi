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

#include "ControlTranslator.h"

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <libcamera/control_ids.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace gts6lwifi {

namespace controls = libcamera::controls;

namespace {

// The software ISP measures every fourth frame. This is two measurements.
constexpr int kSettledFrames = 8;
constexpr float kSettledDifference = 0.03f;
// So that apps don't wait forever in a scene that keeps changing
constexpr int kMaxPrecaptureFrames = 45;

// Lamps are brightest twice in each period of the mains
constexpr int32_t kFlickerPeriod50HzUs = 10'000;
constexpr int32_t kFlickerPeriod60HzUs = 8'333;
// The mains' frequency where the tablet is, for automatic flicker avoidance:
// nothing here can measure it
constexpr char kMainsFrequencyProperty[] = "persist.vendor.gts6lwifi.mains_hz";

// The sensitivity at a gain of 1. The sensors' isn't published.
constexpr float kBaseSensitivity = 100;

uint8_t byteOf(const CameraMetadata& metadata, uint32_t tag, uint8_t fallback) {
    const camera_metadata_ro_entry entry = metadata.find(tag);
    return entry.count > 0 ? entry.data.u8[0] : fallback;
}

int32_t flickerPeriodUs(uint8_t antibanding) {
    switch (antibanding) {
        case ANDROID_CONTROL_AE_ANTIBANDING_MODE_OFF:
            return 0;
        case ANDROID_CONTROL_AE_ANTIBANDING_MODE_50HZ:
            return kFlickerPeriod50HzUs;
        case ANDROID_CONTROL_AE_ANTIBANDING_MODE_60HZ:
            return kFlickerPeriod60HzUs;
        default:
            return ::android::base::GetIntProperty(kMainsFrequencyProperty, 50) == 60
                           ? kFlickerPeriod60HzUs
                           : kFlickerPeriod50HzUs;
    }
}

controls::AwbModeEnum toAwbMode(uint8_t mode) {
    switch (mode) {
        case ANDROID_CONTROL_AWB_MODE_INCANDESCENT:
            return controls::AwbModeIncandescent;
        case ANDROID_CONTROL_AWB_MODE_FLUORESCENT:
            return controls::AwbModeFluorescent;
        case ANDROID_CONTROL_AWB_MODE_DAYLIGHT:
            return controls::AwbModeDaylight;
        case ANDROID_CONTROL_AWB_MODE_CLOUDY_DAYLIGHT:
            return controls::AwbModeCloudy;
        default:
            return controls::AwbModeAuto;
    }
}

bool isContinuous(uint8_t focusMode) {
    return focusMode == ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE ||
           focusMode == ANDROID_CONTROL_AF_MODE_CONTINUOUS_VIDEO;
}

void setByte(CameraMetadata* metadata, uint32_t tag, uint8_t value) {
    metadata->update(tag, &value, 1);
}

void setInt(CameraMetadata* metadata, uint32_t tag, int32_t value) {
    metadata->update(tag, &value, 1);
}

void setLong(CameraMetadata* metadata, uint32_t tag, int64_t value) {
    metadata->update(tag, &value, 1);
}

void setFloat(CameraMetadata* metadata, uint32_t tag, float value) {
    metadata->update(tag, &value, 1);
}

}  // namespace

void ControlTranslator::Settling::update(float value) {
    if (std::abs(value - mValue) <= kSettledDifference * mValue) {
        mStableFrames++;
    } else {
        // Compares with where it settled, so that slow changes count, too
        mValue = value;
        mStableFrames = 0;
    }
}

bool ControlTranslator::Settling::settled() const {
    return mStableFrames >= kSettledFrames;
}

ControlTranslator::ControlTranslator(const CameraInfo& info,
                                     const libcamera::ControlInfoMap& available)
    : mInfo(info), mAvailable(available) {}

libcamera::ControlList ControlTranslator::toControls(const CameraMetadata& settings) {
    libcamera::ControlList result(mAvailable);
    const auto set = [&](const auto& control, const auto& value) {
        if (mAvailable.count(&control) != 0) result.set(control, value);
    };

    // Exposure
    const camera_metadata_ro_entry fps = settings.find(ANDROID_CONTROL_AE_TARGET_FPS_RANGE);
    if (fps.count == 2 && fps.data.i32[0] > 0 && fps.data.i32[1] >= fps.data.i32[0]) {
        const std::array<int64_t, 2> durations = {1'000'000 / fps.data.i32[1],
                                                  1'000'000 / fps.data.i32[0]};
        set(controls::FrameDurationLimits, std::span<const int64_t, 2>(durations));
    }

    const camera_metadata_ro_entry compensation =
            settings.find(ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION);
    if (compensation.count == 1) {
        set(controls::ExposureValue, static_cast<float>(compensation.data.i32[0]) /
                                             static_cast<float>(CameraInfo::kExposureStepsPerStop));
    }

    // In manual mode, without values, libcamera keeps the last ones
    const bool exposureLocked = byteOf(settings, ANDROID_CONTROL_AE_LOCK,
                                       ANDROID_CONTROL_AE_LOCK_OFF) == ANDROID_CONTROL_AE_LOCK_ON;
    set(controls::ExposureTimeMode,
        exposureLocked ? controls::ExposureTimeModeManual : controls::ExposureTimeModeAuto);
    set(controls::AnalogueGainMode,
        exposureLocked ? controls::AnalogueGainModeManual : controls::AnalogueGainModeAuto);

    const int32_t period = flickerPeriodUs(byteOf(settings, ANDROID_CONTROL_AE_ANTIBANDING_MODE,
                                                  ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO));
    set(controls::AeFlickerMode,
        period != 0 ? controls::AeFlickerModeManual : controls::AeFlickerModeOff);
    if (period != 0) set(controls::AeFlickerPeriod, period);

    // White balance. The lock is for the automatic mode only.
    const uint8_t awbMode =
            byteOf(settings, ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_AWB_MODE_AUTO);
    const bool whiteBalanceLocked =
            awbMode == ANDROID_CONTROL_AWB_MODE_AUTO &&
            byteOf(settings, ANDROID_CONTROL_AWB_LOCK, ANDROID_CONTROL_AWB_LOCK_OFF) ==
                    ANDROID_CONTROL_AWB_LOCK_ON;
    set(controls::AwbMode, toAwbMode(awbMode));
    set(controls::AwbEnable, !whiteBalanceLocked);

    if (mAvailable.count(&controls::AfMode) != 0) focusControls(settings, &result);
    return result;
}

void ControlTranslator::focusControls(const CameraMetadata& settings,
                                      libcamera::ControlList* result) {
    const uint8_t mode = byteOf(settings, ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_MODE_OFF);
    const uint8_t trigger =
            byteOf(settings, ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AF_TRIGGER_IDLE);

    if (isContinuous(mode)) {
        result->set(controls::AfMode, controls::AfModeContinuous);
        // The trigger locks the focus: for photos once a scan in progress is
        // over, for video at once. A new mode starts without the lock.
        if (trigger == ANDROID_CONTROL_AF_TRIGGER_START) {
            result->set(controls::AfPause, mode == ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE
                                                   ? controls::AfPauseDeferred
                                                   : controls::AfPauseImmediate);
        } else if (trigger == ANDROID_CONTROL_AF_TRIGGER_CANCEL || mode != mFocusMode) {
            result->set(controls::AfPause, controls::AfPauseResume);
        }
    } else if (mode == ANDROID_CONTROL_AF_MODE_AUTO) {
        result->set(controls::AfMode, controls::AfModeAuto);
        if (trigger == ANDROID_CONTROL_AF_TRIGGER_START) {
            result->set(controls::AfTrigger, controls::AfTriggerStart);
        } else if (trigger == ANDROID_CONTROL_AF_TRIGGER_CANCEL) {
            result->set(controls::AfTrigger, controls::AfTriggerCancel);
        }
    } else {
        result->set(controls::AfMode, controls::AfModeManual);
    }
    mFocusMode = mode;
}

void ControlTranslator::toResult(const libcamera::ControlList& metadata, CameraMetadata* result) {
    mGain = metadata.get(controls::AnalogueGain).value_or(mGain);
    if (const auto exposure = metadata.get(controls::ExposureTime)) {
        mExposureTimeNs = static_cast<int64_t>(*exposure) * 1000;
    }
    if (const auto duration = metadata.get(controls::FrameDuration)) {
        mFrameDurationNs = *duration * 1000;
    }
    if (const auto gains = metadata.get(controls::ColourGains)) {
        mColourGains = {(*gains)[0], (*gains)[1]};
    }
    mRedGain.update(mColourGains[0]);
    mBlueGain.update(mColourGains[1]);
    mAfState = metadata.get(controls::AfState).value_or(mAfState);
    mAfPauseState = metadata.get(controls::AfPauseState).value_or(mAfPauseState);
    mExposure.update(static_cast<float>(mExposureTimeNs) * mGain);

    setByte(result, ANDROID_CONTROL_AE_STATE, exposureState(*result));
    setByte(result, ANDROID_CONTROL_AWB_STATE, whiteBalanceState(*result));
    setByte(result, ANDROID_CONTROL_AF_STATE, focusState(*result));

    setLong(result, ANDROID_SENSOR_EXPOSURE_TIME, mExposureTimeNs);
    setLong(result, ANDROID_SENSOR_FRAME_DURATION, std::max(mFrameDurationNs, mExposureTimeNs));
    setInt(result, ANDROID_SENSOR_SENSITIVITY,
           static_cast<int32_t>(std::lround(mGain * kBaseSensitivity)));

    setFloat(result, ANDROID_LENS_APERTURE, mInfo.aperture());
    setFloat(result, ANDROID_LENS_FOCAL_LENGTH, mInfo.focalLength());
    setFloat(result, ANDROID_LENS_FILTER_DENSITY, 0);
    setByte(result, ANDROID_LENS_STATE,
            mAfState == controls::AfStateScanning ? ANDROID_LENS_STATE_MOVING
                                                  : ANDROID_LENS_STATE_STATIONARY);
    setByte(result, ANDROID_FLASH_STATE, ANDROID_FLASH_STATE_UNAVAILABLE);
    setByte(result, ANDROID_STATISTICS_SCENE_FLICKER, ANDROID_STATISTICS_SCENE_FLICKER_NONE);
    setByte(result, ANDROID_REQUEST_PIPELINE_DEPTH, CameraInfo::kPipelineDepth);
}

uint8_t ControlTranslator::exposureState(const CameraMetadata& settings) {
    switch (byteOf(settings, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER,
                   ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE)) {
        case ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_START:
            mPrecaptureFrames = 0;
            break;
        case ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_CANCEL:
            mPrecaptureFrames.reset();
            break;
        default:
            break;
    }

    const bool locked = byteOf(settings, ANDROID_CONTROL_AE_LOCK, ANDROID_CONTROL_AE_LOCK_OFF) ==
                        ANDROID_CONTROL_AE_LOCK_ON;
    if (mPrecaptureFrames) {
        // At least one frame, for apps to see the state
        if ((*mPrecaptureFrames)++ == 0) return ANDROID_CONTROL_AE_STATE_PRECAPTURE;
        if (!locked && !mExposure.settled() && *mPrecaptureFrames < kMaxPrecaptureFrames) {
            return ANDROID_CONTROL_AE_STATE_PRECAPTURE;
        }
        mPrecaptureFrames.reset();
        if (!locked) return ANDROID_CONTROL_AE_STATE_CONVERGED;
    }
    if (locked) return ANDROID_CONTROL_AE_STATE_LOCKED;
    return mExposure.settled() ? ANDROID_CONTROL_AE_STATE_CONVERGED
                               : ANDROID_CONTROL_AE_STATE_SEARCHING;
}

uint8_t ControlTranslator::whiteBalanceState(const CameraMetadata& settings) {
    if (byteOf(settings, ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_AWB_MODE_AUTO) !=
        ANDROID_CONTROL_AWB_MODE_AUTO) {
        return ANDROID_CONTROL_AWB_STATE_INACTIVE;
    }
    if (byteOf(settings, ANDROID_CONTROL_AWB_LOCK, ANDROID_CONTROL_AWB_LOCK_OFF) ==
        ANDROID_CONTROL_AWB_LOCK_ON) {
        return ANDROID_CONTROL_AWB_STATE_LOCKED;
    }
    return mRedGain.settled() && mBlueGain.settled() ? ANDROID_CONTROL_AWB_STATE_CONVERGED
                                                     : ANDROID_CONTROL_AWB_STATE_SEARCHING;
}

uint8_t ControlTranslator::focusState(const CameraMetadata& settings) {
    const uint8_t mode = byteOf(settings, ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_MODE_OFF);
    if (mode != mResultFocusMode) mFocusTriggered = false;
    mResultFocusMode = mode;
    switch (byteOf(settings, ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AF_TRIGGER_IDLE)) {
        case ANDROID_CONTROL_AF_TRIGGER_START:
            mFocusTriggered = true;
            break;
        case ANDROID_CONTROL_AF_TRIGGER_CANCEL:
            mFocusTriggered = false;
            break;
        default:
            break;
    }
    if (mode == ANDROID_CONTROL_AF_MODE_OFF) return ANDROID_CONTROL_AF_STATE_INACTIVE;

    if (isContinuous(mode)) {
        const bool locked = mAfPauseState == controls::AfPauseStatePaused;
        switch (mAfState) {
            case controls::AfStateFocused:
                return locked ? ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED
                              : ANDROID_CONTROL_AF_STATE_PASSIVE_FOCUSED;
            case controls::AfStateFailed:
                return locked ? ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED
                              : ANDROID_CONTROL_AF_STATE_PASSIVE_UNFOCUSED;
            case controls::AfStateScanning:
                return locked ? ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED
                              : ANDROID_CONTROL_AF_STATE_PASSIVE_SCAN;
            default:
                return locked ? ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED
                              : ANDROID_CONTROL_AF_STATE_INACTIVE;
        }
    }

    // libcamera keeps the last scan's result, and may already have the state of
    // a trigger that comes with a later frame
    if (!mFocusTriggered) return ANDROID_CONTROL_AF_STATE_INACTIVE;
    switch (mAfState) {
        case controls::AfStateScanning:
            return ANDROID_CONTROL_AF_STATE_ACTIVE_SCAN;
        case controls::AfStateFocused:
            return ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED;
        case controls::AfStateFailed:
            return ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED;
        default:
            return ANDROID_CONTROL_AF_STATE_INACTIVE;
    }
}

}  // namespace gts6lwifi
