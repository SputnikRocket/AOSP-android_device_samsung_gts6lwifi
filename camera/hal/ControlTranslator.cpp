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
#include <utility>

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

// The colour matrices' precision
constexpr int32_t kMatrixDenominator = 10'000;

// The noise of raw frames, as estimates: how many electrons a square
// micrometer of a pixel holds, and what reading a pixel adds, in electrons
constexpr double kFullWellPerSquareMicrometer = 4500;
constexpr double kReadNoise = 2;
// The most that the two kinds of green pixels differ: by less than half a
// percent in the factory's measurements of the three modules
constexpr float kGreenSplit = 1.005f;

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

// CONTROL_MODE_OFF turns all the automatic modes off
bool isOff(const CameraMetadata& settings, uint32_t modeTag, uint8_t off, uint8_t fallback) {
    return byteOf(settings, ANDROID_CONTROL_MODE, ANDROID_CONTROL_MODE_AUTO) ==
                   ANDROID_CONTROL_MODE_OFF ||
           byteOf(settings, modeTag, fallback) == off;
}

bool isExposureOff(const CameraMetadata& settings) {
    return isOff(settings, ANDROID_CONTROL_AE_MODE, ANDROID_CONTROL_AE_MODE_OFF,
                 ANDROID_CONTROL_AE_MODE_ON);
}

bool isWhiteBalanceOff(const CameraMetadata& settings) {
    return isOff(settings, ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_AWB_MODE_OFF,
                 ANDROID_CONTROL_AWB_MODE_AUTO);
}

uint8_t focusModeOf(const CameraMetadata& settings) {
    const bool off = isOff(settings, ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_MODE_OFF,
                           ANDROID_CONTROL_AF_MODE_OFF);
    return off ? ANDROID_CONTROL_AF_MODE_OFF
               : byteOf(settings, ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_MODE_OFF);
}

// Limits a value to what a control takes
template <typename T>
T limit(const libcamera::ControlInfoMap& available, const libcamera::ControlId& control, T value) {
    const auto info = available.find(&control);
    if (info == available.end()) return value;
    return std::clamp(value, info->second.min().get<T>(), info->second.max().get<T>());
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
                                     const libcamera::ControlInfoMap& available, Size frameSize)
    : mInfo(info), mAvailable(available), mFrameSize(frameSize) {}

template <typename Control, typename Value>
void ControlTranslator::set(libcamera::ControlList* list, const Control& control,
                            const Value& value) const {
    if (mAvailable.count(&control) != 0) list->set(control, value);
}

libcamera::ControlList ControlTranslator::toControls(const CameraMetadata& settings,
                                                     const std::optional<Rect>& face) {
    libcamera::ControlList result(mAvailable);
    exposureControls(settings, face, &result);
    colorControls(settings, &result);
    if (mAvailable.count(&controls::AfMode) != 0) focusControls(settings, face, &result);
    return result;
}

void ControlTranslator::exposureControls(const CameraMetadata& settings,
                                         const std::optional<Rect>& face,
                                         libcamera::ControlList* result) const {
    if (isExposureOff(settings)) {
        set(result, controls::ExposureTimeMode, controls::ExposureTimeModeManual);
        set(result, controls::AnalogueGainMode, controls::AnalogueGainModeManual);
        const camera_metadata_ro_entry exposure = settings.find(ANDROID_SENSOR_EXPOSURE_TIME);
        if (exposure.count == 1) {
            const auto timeUs = static_cast<int32_t>(
                    std::clamp<int64_t>(exposure.data.i64[0] / 1000, 0, INT32_MAX));
            set(result, controls::ExposureTime,
                limit(mAvailable, controls::ExposureTime, timeUs));
        }
        const camera_metadata_ro_entry sensitivity = settings.find(ANDROID_SENSOR_SENSITIVITY);
        if (sensitivity.count == 1) {
            const float gain = static_cast<float>(sensitivity.data.i32[0]) /
                               CameraInfo::kBaseSensitivity;
            set(result, controls::AnalogueGain, limit(mAvailable, controls::AnalogueGain, gain));
        }
        const camera_metadata_ro_entry duration = settings.find(ANDROID_SENSOR_FRAME_DURATION);
        if (duration.count == 1) {
            // libcamera limits it, also to the exposure
            const std::array<int64_t, 2> durations = {duration.data.i64[0] / 1000,
                                                      duration.data.i64[0] / 1000};
            set(result, controls::FrameDurationLimits, std::span<const int64_t, 2>(durations));
        }
        return;
    }

    const camera_metadata_ro_entry fps = settings.find(ANDROID_CONTROL_AE_TARGET_FPS_RANGE);
    if (fps.count == 2 && fps.data.i32[0] > 0 && fps.data.i32[1] >= fps.data.i32[0]) {
        const std::array<int64_t, 2> durations = {1'000'000 / fps.data.i32[1],
                                                  1'000'000 / fps.data.i32[0]};
        set(result, controls::FrameDurationLimits, std::span<const int64_t, 2>(durations));
    }

    const camera_metadata_ro_entry compensation =
            settings.find(ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION);
    if (compensation.count == 1) {
        set(result, controls::ExposureValue,
            static_cast<float>(compensation.data.i32[0]) /
                    static_cast<float>(CameraInfo::kExposureStepsPerStop));
    }

    // In manual mode, without values, libcamera keeps the last ones
    const bool locked = byteOf(settings, ANDROID_CONTROL_AE_LOCK, ANDROID_CONTROL_AE_LOCK_OFF) ==
                        ANDROID_CONTROL_AE_LOCK_ON;
    set(result, controls::ExposureTimeMode,
        locked ? controls::ExposureTimeModeManual : controls::ExposureTimeModeAuto);
    set(result, controls::AnalogueGainMode,
        locked ? controls::AnalogueGainModeManual : controls::AnalogueGainModeAuto);

    const int32_t period = flickerPeriodUs(byteOf(settings, ANDROID_CONTROL_AE_ANTIBANDING_MODE,
                                                  ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO));
    set(result, controls::AeFlickerMode,
        period != 0 ? controls::AeFlickerModeManual : controls::AeFlickerModeOff);
    if (period != 0) set(result, controls::AeFlickerPeriod, period);

    // Without a region, what the zoom shows
    const Rect crop = mInfo.cropRegion(settings);
    std::optional<Rect> region = meteringRegion(settings, ANDROID_CONTROL_AE_REGIONS);
    if (!region && face) {
        // With as much of what is around it, which keeps dark and light skin
        // from looking the same
        const Rect around = {face->left - face->width / 2, face->top - face->height / 2,
                             face->width * 2, face->height * 2};
        region = visiblePart(around, settings);
    }
    if (region || crop.width < static_cast<float>(mInfo.activeArray().width)) {
        const std::array<libcamera::Rectangle, 1> windows = {
                mInfo.toSensor(region.value_or(crop))};
        set(result, controls::AeMeteringMode, controls::AeMeteringModeCustom);
        set(result, controls::draft::AeWindows, std::span<const libcamera::Rectangle>(windows));
    } else {
        set(result, controls::AeMeteringMode, controls::AeMeteringModeMatrix);
    }
}

void ControlTranslator::colorControls(const CameraMetadata& settings,
                                      libcamera::ControlList* result) const {
    set(result, controls::LensShadingCorrectionEnable,
        byteOf(settings, ANDROID_SHADING_MODE, ANDROID_SHADING_MODE_FAST) !=
                ANDROID_SHADING_MODE_OFF);
    set(result, controls::draft::LensShadingMapMode,
        byteOf(settings, ANDROID_STATISTICS_LENS_SHADING_MAP_MODE,
               ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF) ==
                        ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_ON
                ? controls::draft::LensShadingMapModeOn
                : controls::draft::LensShadingMapModeOff);

    if (isWhiteBalanceOff(settings)) {
        // Without values, libcamera keeps the last ones
        set(result, controls::AwbEnable, false);
        if (byteOf(settings, ANDROID_COLOR_CORRECTION_MODE, ANDROID_COLOR_CORRECTION_MODE_FAST) !=
            ANDROID_COLOR_CORRECTION_MODE_TRANSFORM_MATRIX) {
            return;
        }
        const camera_metadata_ro_entry gains = settings.find(ANDROID_COLOR_CORRECTION_GAINS);
        if (gains.count == 4) {
            // R, two greens, B. libcamera has none for green.
            const float green = (gains.data.f[1] + gains.data.f[2]) / 2;
            if (green > 0) {
                const std::array<float, 2> colourGains = {
                        limit(mAvailable, controls::ColourGains, gains.data.f[0] / green),
                        limit(mAvailable, controls::ColourGains, gains.data.f[3] / green)};
                set(result, controls::ColourGains, std::span<const float, 2>(colourGains));
            }
        }
        const camera_metadata_ro_entry transform =
                settings.find(ANDROID_COLOR_CORRECTION_TRANSFORM);
        if (transform.count == 9) {
            std::array<float, 9> matrix;
            for (size_t i = 0; i < matrix.size(); i++) {
                const camera_metadata_rational_t& value = transform.data.r[i];
                matrix[i] = limit(mAvailable, controls::ColourCorrectionMatrix,
                                  value.denominator != 0
                                          ? static_cast<float>(value.numerator) /
                                                    static_cast<float>(value.denominator)
                                          : 0.0f);
            }
            set(result, controls::ColourCorrectionMatrix, std::span<const float, 9>(matrix));
        }
        return;
    }

    // The lock is for the automatic mode only
    const uint8_t mode = byteOf(settings, ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_AWB_MODE_AUTO);
    const bool locked = mode == ANDROID_CONTROL_AWB_MODE_AUTO &&
                        byteOf(settings, ANDROID_CONTROL_AWB_LOCK, ANDROID_CONTROL_AWB_LOCK_OFF) ==
                                ANDROID_CONTROL_AWB_LOCK_ON;
    set(result, controls::AwbMode, toAwbMode(mode));
    set(result, controls::AwbEnable, !locked);
}

std::optional<Rect> ControlTranslator::meteringRegion(const CameraMetadata& settings,
                                                      uint32_t tag) const {
    // The corners, the second one outside, and the weight, which is 0 for none
    const camera_metadata_ro_entry entry = settings.find(tag);
    if (entry.count < 5 || entry.data.i32[4] <= 0) return std::nullopt;
    const int32_t* const corners = entry.data.i32;
    const Rect requested = {static_cast<float>(corners[0]), static_cast<float>(corners[1]),
                            static_cast<float>(corners[2]) - static_cast<float>(corners[0]),
                            static_cast<float>(corners[3]) - static_cast<float>(corners[1])};
    return visiblePart(requested, settings);
}

std::optional<Rect> ControlTranslator::visiblePart(const Rect& rect,
                                                   const CameraMetadata& settings) const {
    const Rect visible = intersect(rect, mInfo.cropRegion(settings));
    if (visible.width < 1 || visible.height < 1) return std::nullopt;
    return visible;
}

void ControlTranslator::focusControls(const CameraMetadata& settings,
                                      const std::optional<Rect>& face,
                                      libcamera::ControlList* result) {
    // Without a region, the middle of what the zoom shows
    const Rect crop = mInfo.cropRegion(settings);
    std::optional<Rect> region = meteringRegion(settings, ANDROID_CONTROL_AF_REGIONS);
    if (!region && face) region = visiblePart(*face, settings);
    if (region || crop.width < static_cast<float>(mInfo.activeArray().width)) {
        const Rect middle = {crop.left + crop.width / 3, crop.top + crop.height / 3,
                             crop.width / 3, crop.height / 3};
        const std::array<libcamera::Rectangle, 1> windows = {
                mInfo.toSensor(region.value_or(middle))};
        set(result, controls::AfMetering, controls::AfMeteringWindows);
        set(result, controls::AfWindows, std::span<const libcamera::Rectangle>(windows));
    } else {
        set(result, controls::AfMetering, controls::AfMeteringAuto);
    }

    const uint8_t mode = focusModeOf(settings);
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
        const camera_metadata_ro_entry distance = settings.find(ANDROID_LENS_FOCUS_DISTANCE);
        if (distance.count == 1) {
            set(result, controls::LensPosition,
                limit(mAvailable, controls::LensPosition, distance.data.f[0]));
        }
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
    focusResult(metadata, result);
    colorResult(metadata, result);
    if (mInfo.hasRawFrames()) rawResult(result);
    mExposure.update(static_cast<float>(mExposureTimeNs) * mGain);

    setByte(result, ANDROID_CONTROL_AE_STATE, exposureState(*result));
    setByte(result, ANDROID_CONTROL_AWB_STATE, whiteBalanceState(*result));
    setByte(result, ANDROID_CONTROL_AF_STATE, focusState(*result));

    setLong(result, ANDROID_SENSOR_EXPOSURE_TIME, mExposureTimeNs);
    setLong(result, ANDROID_SENSOR_FRAME_DURATION, std::max(mFrameDurationNs, mExposureTimeNs));
    setInt(result, ANDROID_SENSOR_SENSITIVITY,
           static_cast<int32_t>(std::lround(mGain * CameraInfo::kBaseSensitivity)));

    setFloat(result, ANDROID_LENS_APERTURE, mInfo.aperture());
    setFloat(result, ANDROID_LENS_FOCAL_LENGTH, mInfo.focalLength());
    setFloat(result, ANDROID_LENS_FILTER_DENSITY, 0);
    setByte(result, ANDROID_FLASH_STATE, ANDROID_FLASH_STATE_UNAVAILABLE);
    setByte(result, ANDROID_STATISTICS_SCENE_FLICKER, ANDROID_STATISTICS_SCENE_FLICKER_NONE);
    setByte(result, ANDROID_REQUEST_PIPELINE_DEPTH, CameraInfo::kPipelineDepth);

    // The regions that were measured
    for (const uint32_t tag : {ANDROID_CONTROL_AE_REGIONS, ANDROID_CONTROL_AF_REGIONS}) {
        if (!result->exists(tag)) continue;
        std::array<int32_t, 5> values = {};
        if (const std::optional<Rect> region = meteringRegion(*result, tag)) {
            values = {static_cast<int32_t>(region->left), static_cast<int32_t>(region->top),
                      static_cast<int32_t>(region->left + region->width),
                      static_cast<int32_t>(region->top + region->height),
                      std::as_const(*result).find(tag).data.i32[4]};
        }
        result->update(tag, values.data(), values.size());
    }
}

void ControlTranslator::focusResult(const libcamera::ControlList& metadata,
                                    CameraMetadata* result) {
    mAfState = metadata.get(controls::AfState).value_or(mAfState);
    mAfPauseState = metadata.get(controls::AfPauseState).value_or(mAfPauseState);

    bool moving = mAfState == controls::AfStateScanning;
    if (mInfo.hasFocusDistance()) {
        const float distance = metadata.get(controls::LensPosition).value_or(mFocusDistance);
        moving = moving || distance != mFocusDistance;
        mFocusDistance = distance;
        // The search goes a bit beyond the range that is calibrated
        const float reported = limit(mAvailable, controls::LensPosition, distance);
        setFloat(result, ANDROID_LENS_FOCUS_DISTANCE, reported);
        const auto [near, far] = mInfo.focusRange(reported);
        const std::array<float, 2> range = {near, far};
        result->update(ANDROID_LENS_FOCUS_RANGE, range.data(), range.size());
    }
    setByte(result, ANDROID_LENS_STATE,
            moving ? ANDROID_LENS_STATE_MOVING : ANDROID_LENS_STATE_STATIONARY);
}

void ControlTranslator::colorResult(const libcamera::ControlList& metadata,
                                    CameraMetadata* result) {
    if (const auto gains = metadata.get(controls::ColourGains)) {
        mColourGains = {(*gains)[0], (*gains)[1]};
    }
    mRedGain.update(mColourGains[0]);
    mBlueGain.update(mColourGains[1]);
    if (const auto matrix = metadata.get(controls::ColourCorrectionMatrix)) {
        std::copy(matrix->begin(), matrix->end(), mColourMatrix.begin());
    }

    // Only cameras with manual colours have these in their settings
    if (result->exists(ANDROID_COLOR_CORRECTION_GAINS)) {
        const std::array<float, 4> gains = {mColourGains[0], 1, 1, mColourGains[1]};
        result->update(ANDROID_COLOR_CORRECTION_GAINS, gains.data(), gains.size());
    }
    if (result->exists(ANDROID_COLOR_CORRECTION_TRANSFORM)) {
        std::array<camera_metadata_rational_t, 9> transform;
        std::transform(mColourMatrix.begin(), mColourMatrix.end(), transform.begin(),
                       [](float value) -> camera_metadata_rational_t {
                           return {static_cast<int32_t>(std::lround(value * kMatrixDenominator)),
                                   kMatrixDenominator};
                       });
        result->update(ANDROID_COLOR_CORRECTION_TRANSFORM, transform.data(), transform.size());
    }

    if (byteOf(*result, ANDROID_STATISTICS_LENS_SHADING_MAP_MODE,
               ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF) ==
        ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_ON) {
        constexpr Size kGrid = CameraInfo::kShadingMapSize;
        constexpr size_t kGains = 4 * kGrid.width * kGrid.height;
        const auto map = metadata.get(controls::draft::LensShadingMap);
        if (map && map->size() == kGains) {
            mShadingMap = frameToActiveArray(*map, kGrid, mInfo.activeArray(), mFrameSize);
            // Android's gains don't darken
            for (float& gain : mShadingMap) gain = std::max(gain, 1.0f);
        }
        if (mShadingMap.empty()) mShadingMap.assign(kGains, 1.0f);
        result->update(ANDROID_STATISTICS_LENS_SHADING_MAP, mShadingMap.data(),
                       mShadingMap.size());
    }
}

void ControlTranslator::rawResult(CameraMetadata* result) const {
    const auto neutral = [](float gain) -> camera_metadata_rational_t {
        return {static_cast<int32_t>(std::lround(kMatrixDenominator / gain)), kMatrixDenominator};
    };
    const std::array<camera_metadata_rational_t, 3> neutralPoint = {
            neutral(mColourGains[0]), neutral(1), neutral(mColourGains[1])};
    result->update(ANDROID_SENSOR_NEUTRAL_COLOR_POINT, neutralPoint.data(), neutralPoint.size());

    const double fullWell =
            kFullWellPerSquareMicrometer * std::pow(mInfo.pixelMicrometers(), 2) / mGain;
    const double shot = 1 / fullWell;
    const double read = std::pow(kReadNoise / fullWell, 2);
    // For each colour filter
    const std::array<double, 8> noise = {shot, read, shot, read, shot, read, shot, read};
    result->update(ANDROID_SENSOR_NOISE_PROFILE, noise.data(), noise.size());

    setFloat(result, ANDROID_SENSOR_GREEN_SPLIT, kGreenSplit);
}

uint8_t ControlTranslator::exposureState(const CameraMetadata& settings) {
    if (isExposureOff(settings)) {
        mPrecaptureFrames.reset();
        return ANDROID_CONTROL_AE_STATE_INACTIVE;
    }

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
    if (isWhiteBalanceOff(settings) ||
        byteOf(settings, ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_AWB_MODE_AUTO) !=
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
    const uint8_t mode = focusModeOf(settings);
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
