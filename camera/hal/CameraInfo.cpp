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

#include "CameraInfo.h"

#include <aidl/android/hardware/camera/device/CameraBlob.h>
#include <aidl/android/hardware/camera/device/StreamConfigurationMode.h>
#include <aidl/android/hardware/camera/device/StreamRotation.h>
#include <aidl/android/hardware/camera/device/StreamType.h>
#include <android-base/logging.h>
#include <libcamera/control_ids.h>
#include <libcamera/formats.h>
#include <libcamera/property_ids.h>
#include <system/graphics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <span>
#include <utility>

#include "DngColors.h"
#include "FaceDetector.h"

namespace gts6lwifi {

using ::aidl::android::hardware::camera::device::CameraBlob;
using ::aidl::android::hardware::camera::device::StreamConfigurationMode;
using ::aidl::android::hardware::camera::device::StreamRotation;
using ::aidl::android::hardware::camera::device::StreamType;
using ::aidl::android::hardware::camera::metadata::RequestAvailableDynamicRangeProfilesMap;
using ::aidl::android::hardware::camera::metadata::ScalerAvailableStreamUseCases;
using ::aidl::android::hardware::graphics::common::Dataspace;
using ::aidl::android::hardware::graphics::common::PixelFormat;

struct CameraInfo::Module {
    const char* model;
    uint8_t facing;
    // Samsung publishes the pixels' size, the aperture, and the focal length
    // that a 35 mm film camera would have, from which the lens' own follows
    float pixelMicrometers;
    float aperture;
    float focalLength;
    // From its tuning (camera/tuning)
    LightTuning incandescent;  // 2850 K
    LightTuning daylight;      // 5000 K
    // Of the sensor's modes (its driver), the smallest first
    std::array<Readout, 2> readouts;
};

namespace {

// Stock's colour matrices. Only the main camera has one of its own.
constexpr Matrix kIncandescentS5k3m5 = {1.3917f,  -0.2716f, -0.1201f,  //
                                        -0.2062f, 1.2281f,  -0.0219f,  //
                                        -0.0181f, -0.9288f, 1.9469f};
constexpr Matrix kIncandescent = {1.5995f,  -0.4602f, -0.1393f,  //
                                  -0.2879f, 1.3135f,  -0.0255f,  //
                                  -0.1001f, -1.5046f, 2.6047f};
constexpr Matrix kDaylight = {2.2087f,  -1.2345f, 0.0258f,   //
                              -0.1409f, 1.5213f,  -0.3804f,  //
                              0.0446f,  -0.7803f, 1.7357f};

}  // namespace

const CameraInfo::Module CameraInfo::kModules[] = {
        // 26 mm
        {"s5k3m5", ANDROID_LENS_FACING_BACK, 1.0f, 2.0f, 3.15f,
         {{1.18f, 2.602f}, kIncandescentS5k3m5}, {{1.983f, 1.48f}, kDaylight},
         {{{1184, 1634}, {3120, 3322}}}},
        // 26 mm
        {"s5k4ha", ANDROID_LENS_FACING_FRONT, 1.12f, 2.0f, 2.75f,
         {{1.0635f, 2.705f}, kIncandescent}, {{1.7272f, 1.7391f}, kDaylight},
         {{{1836, 2516}, {2448, 2516}}}},
        // 12 mm
        {"s5k5e9", ANDROID_LENS_FACING_BACK, 1.12f, 2.2f, 1.0f,
         {{1.169f, 2.994f}, kIncandescent}, {{1.8614f, 1.8668f}, kDaylight},
         {{{1932, 2030}}}},
};

namespace controls = libcamera::controls;

namespace {

constexpr int64_t kSecondNs = 1'000'000'000;
// Frames at up to 30 per second in all sensor modes, and down to 15 in the
// dark
constexpr int32_t kMaxFps = 30;
constexpr int32_t kMinFps = 15;
constexpr int64_t kMinFrameDurationNs = kSecondNs / kMaxFps;
constexpr int64_t kMaxFrameDurationNs = kSecondNs / kMinFps;
// Compressing the largest photo, on one of the large cores
constexpr int64_t kJpegStallNs = kSecondNs / 3;
constexpr int32_t kMaxProcessedStreams = 3;
constexpr int32_t kMaxJpegStreams = 1;
constexpr int32_t kMaxRawStreams = 1;
// The CPU unpacks raw frames
constexpr int64_t kRawFrameDurationNs = kSecondNs / 15;
constexpr int32_t kRawWhiteLevel = 1023;
constexpr int32_t kRawBlackLevel = 64;  // as in the tuning
constexpr int32_t kPostRawSensitivityBoost = 100;  // none
// The white points of the lights that raw frames' colours are described for
constexpr std::array<float, 3> kWhiteA = {1.0985f, 1.0f, 0.3558f};
constexpr std::array<float, 3> kWhiteD50 = {0.9642f, 1.0f, 0.8251f};
constexpr int32_t kMatrixDenominator = 10'000;
constexpr int32_t kMaxExposureCompensation = 2 * CameraInfo::kExposureStepsPerStop;
// The closest that the lens focuses, about 10 cm, if its positions aren't
// calibrated
constexpr float kMinFocusDiopters = 10.0f;
// What still looks sharp is spread over at most this part of the picture's
// diagonal
constexpr float kCircleOfConfusion = 1.0f / 1500;
constexpr int32_t kMaxToneCurvePoints = 128;

// The software ISP's frames leave out some of the sensor's columns. It scales
// smaller ones, but not well.
constexpr int32_t kFrameBorder = 8;

// The sizes of the streams besides a camera's largest ones, as far as its
// frames have them
constexpr Size kStreamSizes[] = {
        {3840, 2160}, {2560, 1440}, {2048, 1536}, {1920, 1440}, {1920, 1080}, {1600, 1200},
        {1440, 1080}, {1280, 960},  {1280, 720},  {1024, 768},  {960, 720},   {800, 600},
        {720, 480},   {640, 480},   {640, 360},   {352, 288},   {320, 240},   {176, 144},
};

template <typename T>
void set(CameraMetadata* metadata, uint32_t tag, const std::vector<T>& values) {
    if (metadata->update(tag, values.data(), values.size()) != ::android::OK) {
        LOG(ERROR) << "Cannot set the metadata 0x" << std::hex << tag;
    }
}

void setBytes(CameraMetadata* metadata, uint32_t tag, const std::vector<uint8_t>& values) {
    set(metadata, tag, values);
}

void setInts(CameraMetadata* metadata, uint32_t tag, const std::vector<int32_t>& values) {
    set(metadata, tag, values);
}

void setLongs(CameraMetadata* metadata, uint32_t tag, const std::vector<int64_t>& values) {
    set(metadata, tag, values);
}

void setFloats(CameraMetadata* metadata, uint32_t tag, const std::vector<float>& values) {
    set(metadata, tag, values);
}

void setMatrix(CameraMetadata* metadata, uint32_t tag, const Matrix& matrix) {
    std::vector<camera_metadata_rational_t> values;
    for (const float value : matrix) {
        values.push_back({static_cast<int32_t>(std::lround(value * kMatrixDenominator)),
                          kMatrixDenominator});
    }
    set(metadata, tag, values);
}

std::vector<int32_t> tagsOf(const CameraMetadata& metadata) {
    std::vector<int32_t> tags;
    const camera_metadata_t* buffer = metadata.getAndLock();
    for (size_t i = 0; i < get_camera_metadata_entry_count(buffer); i++) {
        camera_metadata_ro_entry_t entry;
        if (get_camera_metadata_ro_entry(buffer, i, &entry) == 0) {
            tags.push_back(static_cast<int32_t>(entry.tag));
        }
    }
    metadata.unlock(buffer);
    return tags;
}

// The largest size of an aspect ratio within another, even in both directions
Size largestSize(Size within, Size ratio) {
    const int32_t scale = std::min(within.width / ratio.width, within.height / ratio.height) & ~1;
    return {ratio.width * scale, ratio.height * scale};
}

bool isWide(Size size) {
    return size.width * 9 >= size.height * 16;
}

// The middle of a frame that wide streams show, with an even height as the ISP
// needs
Size widePartOf(Size frame) {
    return {frame.width, (frame.width * 9 + 31) / 32 * 2};
}

bool fits(Size size, Size within) {
    return size.width <= within.width && size.height <= within.height;
}

// The sizes of libcamera's RGB frames, one for each sensor mode
Size sensorArrayOf(const libcamera::Camera& camera, Size pixelArray) {
    const auto array = camera.properties()
                               .get(libcamera::properties::PixelArrayArea)
                               .value_or(libcamera::Rectangle());
    return {std::max(static_cast<int32_t>(array.width), pixelArray.width),
            std::max(static_cast<int32_t>(array.height), pixelArray.height)};
}

// The order of the colour filters in raw frames that this HAL can unpack
std::optional<uint8_t> colorFiltersOf(const libcamera::PixelFormat& format) {
    if (format == libcamera::formats::SRGGB10_CSI2P) {
        return ANDROID_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT_RGGB;
    }
    if (format == libcamera::formats::SGRBG10_CSI2P) {
        return ANDROID_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT_GRBG;
    }
    if (format == libcamera::formats::SGBRG10_CSI2P) {
        return ANDROID_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT_GBRG;
    }
    if (format == libcamera::formats::SBGGR10_CSI2P) {
        return ANDROID_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT_BGGR;
    }
    return std::nullopt;
}

float maxLensPosition(const libcamera::ControlInfoMap& controls) {
    const auto position = controls.find(&controls::LensPosition);
    return position != controls.end() ? position->second.max().get<float>() : 0;
}

bool hasControls(const libcamera::ControlInfoMap& available,
                 std::initializer_list<const libcamera::ControlId*> needed) {
    return std::all_of(needed.begin(), needed.end(), [&](const libcamera::ControlId* id) {
        return available.count(id) != 0;
    });
}

// The curve that turns linear values to sRGB's, as (in, out) points
std::vector<float> srgbCurve() {
    constexpr int kPoints = 32;
    std::vector<float> curve;
    for (int i = 0; i < kPoints; i++) {
        // Closer together where the curve is steep
        const float root = static_cast<float>(i) / (kPoints - 1);
        const float in = root * root;
        const float out = in <= 0.0031308f ? 12.92f * in : 1.055f * std::pow(in, 1 / 2.4f) - 0.055f;
        curve.insert(curve.end(), {in, std::min(out, 1.0f)});
    }
    return curve;
}

}  // namespace

AidlMetadata toAidl(const CameraMetadata& metadata) {
    AidlMetadata result;
    if (metadata.isEmpty()) return result;
    const camera_metadata_t* buffer = metadata.getAndLock();
    const auto* bytes = reinterpret_cast<const uint8_t*>(buffer);
    result.metadata.assign(bytes, bytes + get_camera_metadata_size(buffer));
    metadata.unlock(buffer);
    return result;
}

CameraMetadata fromAidl(const std::vector<uint8_t>& metadata) {
    if (metadata.empty()) return {};
    // Copies it if need be: it may not be aligned
    size_t size = metadata.size();
    return CameraMetadata(allocate_copy_camera_metadata_checked(
            reinterpret_cast<const camera_metadata_t*>(metadata.data()), size));
}

std::unique_ptr<CameraInfo> CameraInfo::create(libcamera::Camera& camera) {
    const std::string model(
            camera.properties().get(libcamera::properties::Model).value_or(std::string_view()));
    const auto module = std::find_if(std::begin(kModules), std::end(kModules),
                                     [&model](const Module& m) { return model == m.model; });
    if (module == std::end(kModules)) {
        LOG(WARNING) << camera.id() << ": unknown sensor " << model;
        return nullptr;
    }

    Modes modes = findModes(camera);
    if (modes.frameSizes.empty()) {
        LOG(ERROR) << camera.id() << ": no frame sizes";
        return nullptr;
    }
    return std::unique_ptr<CameraInfo>(new CameraInfo(camera, *module, std::move(modes)));
}

CameraInfo::Modes CameraInfo::findModes(libcamera::Camera& camera) {
    const auto raw = camera.generateConfiguration({libcamera::StreamRole::Raw});
    const auto processed = camera.generateConfiguration({libcamera::StreamRole::Viewfinder});
    if (!raw || raw->empty() || !processed || processed->empty()) return {};

    Modes modes;
    modes.rawFormat = raw->at(0).pixelFormat;
    std::vector<Size>& sizes = modes.frameSizes;
    libcamera::StreamConfiguration& stream = processed->at(0);
    const auto hasFrames = [&](Size size) {
        stream.pixelFormat = libcamera::formats::ABGR8888;
        stream.size = libcamera::Size(static_cast<unsigned int>(size.width),
                                      static_cast<unsigned int>(size.height));
        const libcamera::Size wanted = stream.size;
        return processed->validate() != libcamera::CameraConfiguration::Invalid &&
               stream.pixelFormat == libcamera::formats::ABGR8888 && stream.size == wanted;
    };
    for (const libcamera::Size& mode : raw->at(0).formats().sizes(modes.rawFormat)) {
        const Size size = {static_cast<int32_t>(mode.width) - kFrameBorder,
                           static_cast<int32_t>(mode.height)};
        if (!hasFrames(size)) {
            LOG(WARNING) << camera.id() << ": no RGB frames in the mode " << mode;
            continue;
        }
        sizes.push_back(size);
    }
    const auto smaller = [](Size a, Size b) {
        return std::pair(a.width, a.height) < std::pair(b.width, b.height);
    };
    std::sort(sizes.begin(), sizes.end(), smaller);

    // Wide streams don't need all of the largest frames, which take the ISP the
    // longest. Some sensors have a mode for them.
    if (!sizes.empty()) {
        const Size largest = sizes.back();
        const Size wide = widePartOf(largest);
        const bool hasWideMode = std::any_of(sizes.begin(), sizes.end(), [&](Size size) {
            return size.width == largest.width && size.height < largest.height;
        });
        if (!hasWideMode && wide.height < largest.height && hasFrames(wide)) {
            sizes.insert(std::upper_bound(sizes.begin(), sizes.end(), wide, smaller), wide);
        }
    }
    return modes;
}

CameraInfo::CameraInfo(const libcamera::Camera& camera, const Module& module, Modes modes)
    : mId(camera.id()),
      mModule(module),
      mModes(std::move(modes)),
      mActiveArray(mModes.frameSizes.back()),
      mPixelArray({mActiveArray.width + kFrameBorder, mActiveArray.height}),
      mSensorArray(sensorArrayOf(camera, mPixelArray)),
      mHasAutofocus(camera.controls().count(&controls::AfMode) != 0),
      mMinFocusDiopters(maxLensPosition(camera.controls())),
      mHasManualSensor(hasControls(camera.controls(), {&controls::ExposureTime,
                                                       &controls::AnalogueGain,
                                                       &controls::FrameDurationLimits}) &&
                       (!mHasAutofocus || hasFocusDistance())),
      mHasManualPostProcessing(hasControls(
              camera.controls(), {&controls::ColourGains, &controls::ColourCorrectionMatrix,
                                  &controls::LensShadingCorrectionEnable,
                                  &controls::draft::LensShadingMapMode})),
      mHasRawFrames(mHasManualPostProcessing && colorFiltersOf(mModes.rawFormat)) {
    mStreamSizes = {largestSize(mActiveArray, {4, 3}), largestSize(mActiveArray, {16, 9})};
    std::copy_if(std::begin(kStreamSizes), std::end(kStreamSizes), std::back_inserter(mStreamSizes),
                 [this](Size size) {
                     return fits(size, mActiveArray) && size != mStreamSizes[0] &&
                            size != mStreamSizes[1];
                 });

    addCapabilities(camera);
    if (mHasManualSensor) addManualSensor(camera.controls());
    if (mHasManualPostProcessing) addManualPostProcessing();
    if (mHasRawFrames) addRawFrames();
    addStreams();
    addKeys();
}

bool CameraInfo::isFront() const {
    return mModule.facing == ANDROID_LENS_FACING_FRONT;
}

float CameraInfo::aperture() const {
    return mModule.aperture;
}

float CameraInfo::focalLength() const {
    return mModule.focalLength;
}

int32_t CameraInfo::orientation() const {
    return mCharacteristics.find(ANDROID_SENSOR_ORIENTATION).data.i32[0];
}

CameraInfo::Readout CameraInfo::readoutOf(Size frameSize) const {
    for (const Readout& readout : mModule.readouts) {
        if (readout.lines >= frameSize.height) return readout;
    }
    return {frameSize.height, frameSize.height};
}

float CameraInfo::pixelMicrometers() const {
    return mModule.pixelMicrometers;
}

float CameraInfo::hyperfocalDiopters() const {
    const float diagonal = std::hypot(static_cast<float>(mPixelArray.width),
                                      static_cast<float>(mPixelArray.height)) *
                           mModule.pixelMicrometers / 1000;
    const float millimeters = mModule.focalLength * mModule.focalLength /
                              (mModule.aperture * diagonal * kCircleOfConfusion);
    return 1000 / millimeters;
}

std::pair<float, float> CameraInfo::focusRange(float diopters) const {
    const float depth = hyperfocalDiopters();
    return {diopters + depth, std::max(diopters - depth, 0.0f)};
}

Rect CameraInfo::cropRegion(const CameraMetadata& settings) const {
    Rect region = {0, 0, static_cast<float>(mActiveArray.width),
                   static_cast<float>(mActiveArray.height)};
    const camera_metadata_ro_entry requested = settings.find(ANDROID_SCALER_CROP_REGION);
    if (requested.count == 4) {
        region.width = static_cast<float>(requested.data.i32[2]);
        region.height = static_cast<float>(requested.data.i32[3]);
    }
    return centerCropRegion(region, mActiveArray, kMaxZoom);
}

libcamera::Rectangle CameraInfo::toSensor(const Rect& rect) const {
    // The active array is in the middle of the sensor's pixels
    return {static_cast<int>(rect.left) + (mSensorArray.width - mActiveArray.width) / 2,
            static_cast<int>(rect.top) + (mSensorArray.height - mActiveArray.height) / 2,
            static_cast<unsigned int>(rect.width), static_cast<unsigned int>(rect.height)};
}

void CameraInfo::addCapabilities(const libcamera::Camera& camera) {
    CameraMetadata* const info = &mCharacteristics;

    setBytes(info, ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL,
             {ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL_LIMITED});
    std::vector<uint8_t> capabilities = {
            ANDROID_REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE};
    if (mHasManualSensor) {
        capabilities.insert(capabilities.end(),
                            {ANDROID_REQUEST_AVAILABLE_CAPABILITIES_MANUAL_SENSOR,
                             ANDROID_REQUEST_AVAILABLE_CAPABILITIES_READ_SENSOR_SETTINGS});
    }
    if (mHasManualPostProcessing) {
        capabilities.push_back(ANDROID_REQUEST_AVAILABLE_CAPABILITIES_MANUAL_POST_PROCESSING);
    }
    if (mHasRawFrames) capabilities.push_back(ANDROID_REQUEST_AVAILABLE_CAPABILITIES_RAW);
    setBytes(info, ANDROID_REQUEST_AVAILABLE_CAPABILITIES, capabilities);
    setInts(info, ANDROID_REQUEST_PARTIAL_RESULT_COUNT, {1});
    setBytes(info, ANDROID_REQUEST_PIPELINE_MAX_DEPTH, {kPipelineDepth});
    setInts(info, ANDROID_REQUEST_MAX_NUM_INPUT_STREAMS, {0});
    // Raw, processed, and processed with a stall
    setInts(info, ANDROID_REQUEST_MAX_NUM_OUTPUT_STREAMS,
            {mHasRawFrames ? kMaxRawStreams : 0, kMaxProcessedStreams, kMaxJpegStreams});
    // libcamera doesn't say which frame is the first with a request's settings
    setInts(info, ANDROID_SYNC_MAX_LATENCY, {ANDROID_SYNC_MAX_LATENCY_UNKNOWN});

    // Lens
    setBytes(info, ANDROID_LENS_FACING, {mModule.facing});
    setFloats(info, ANDROID_LENS_INFO_AVAILABLE_APERTURES, {mModule.aperture});
    setFloats(info, ANDROID_LENS_INFO_AVAILABLE_FILTER_DENSITIES, {0.0f});
    setFloats(info, ANDROID_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, {mModule.focalLength});
    setBytes(info, ANDROID_LENS_INFO_AVAILABLE_OPTICAL_STABILIZATION,
             {ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF});
    if (hasFocusDistance()) {
        setBytes(info, ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION,
                 {ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION_APPROXIMATE});
        setFloats(info, ANDROID_LENS_INFO_MINIMUM_FOCUS_DISTANCE, {mMinFocusDiopters});
        setFloats(info, ANDROID_LENS_INFO_HYPERFOCAL_DISTANCE, {hyperfocalDiopters()});
    } else {
        setBytes(info, ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION,
                 {ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION_UNCALIBRATED});
        setFloats(info, ANDROID_LENS_INFO_MINIMUM_FOCUS_DISTANCE,
                  {mHasAutofocus ? kMinFocusDiopters : 0.0f});
    }

    // Sensor
    const auto rotation = camera.properties().get(libcamera::properties::Rotation).value_or(0);
    setInts(info, ANDROID_SENSOR_INFO_PIXEL_ARRAY_SIZE, {mPixelArray.width, mPixelArray.height});
    for (const uint32_t tag : {ANDROID_SENSOR_INFO_ACTIVE_ARRAY_SIZE,
                               ANDROID_SENSOR_INFO_PRE_CORRECTION_ACTIVE_ARRAY_SIZE}) {
        setInts(info, tag, {kFrameBorder / 2, 0, mActiveArray.width, mActiveArray.height});
    }
    setFloats(info, ANDROID_SENSOR_INFO_PHYSICAL_SIZE,
              {static_cast<float>(mPixelArray.width) * mModule.pixelMicrometers / 1000,
               static_cast<float>(mPixelArray.height) * mModule.pixelMicrometers / 1000});
    setLongs(info, ANDROID_SENSOR_INFO_MAX_FRAME_DURATION, {kMaxFrameDurationNs});
    setBytes(info, ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE,
             {ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE_UNKNOWN});
    // libcamera's rotation is the sensor's, Android's that of its pictures
    setInts(info, ANDROID_SENSOR_ORIENTATION, {(360 - rotation) % 360});
    setInts(info, ANDROID_SENSOR_AVAILABLE_TEST_PATTERN_MODES,
            {ANDROID_SENSOR_TEST_PATTERN_MODE_OFF});

    // Exposure
    setBytes(info, ANDROID_CONTROL_AVAILABLE_MODES, {ANDROID_CONTROL_MODE_AUTO, ANDROID_CONTROL_MODE_USE_SCENE_MODE});
    setBytes(info, ANDROID_CONTROL_AE_AVAILABLE_MODES, {ANDROID_CONTROL_AE_MODE_ON});
    setBytes(info, ANDROID_CONTROL_AE_AVAILABLE_ANTIBANDING_MODES,
             {ANDROID_CONTROL_AE_ANTIBANDING_MODE_OFF, ANDROID_CONTROL_AE_ANTIBANDING_MODE_50HZ,
              ANDROID_CONTROL_AE_ANTIBANDING_MODE_60HZ, ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO});
    setInts(info, ANDROID_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES,
            {kMinFps, kMaxFps, kMaxFps, kMaxFps});
    setInts(info, ANDROID_CONTROL_AE_COMPENSATION_RANGE,
            {-kMaxExposureCompensation, kMaxExposureCompensation});
    set(info, ANDROID_CONTROL_AE_COMPENSATION_STEP,
        std::vector<camera_metadata_rational_t>{{1, kExposureStepsPerStop}});
    setBytes(info, ANDROID_CONTROL_AE_LOCK_AVAILABLE, {ANDROID_CONTROL_AE_LOCK_AVAILABLE_TRUE});

    // White balance: libcamera has more modes than Android's names fit
    setBytes(info, ANDROID_CONTROL_AWB_AVAILABLE_MODES,
             {ANDROID_CONTROL_AWB_MODE_AUTO, ANDROID_CONTROL_AWB_MODE_INCANDESCENT,
              ANDROID_CONTROL_AWB_MODE_FLUORESCENT, ANDROID_CONTROL_AWB_MODE_DAYLIGHT,
              ANDROID_CONTROL_AWB_MODE_CLOUDY_DAYLIGHT});
    setBytes(info, ANDROID_CONTROL_AWB_LOCK_AVAILABLE, {ANDROID_CONTROL_AWB_LOCK_AVAILABLE_TRUE});

    // Focus
    std::vector<uint8_t> afModes = {ANDROID_CONTROL_AF_MODE_OFF};
    if (mHasAutofocus) {
        afModes.insert(afModes.end(),
                       {ANDROID_CONTROL_AF_MODE_AUTO, ANDROID_CONTROL_AF_MODE_CONTINUOUS_VIDEO,
                        ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE});
    }
    setBytes(info, ANDROID_CONTROL_AF_AVAILABLE_MODES, afModes);
    // Exposure, white balance and focus
    setInts(info, ANDROID_CONTROL_MAX_REGIONS, {1, 0, mHasAutofocus ? 1 : 0});

    // Faces: where they are, and exposure and focus for them. The overrides
    // aren't used with this scene mode.
    setBytes(info, ANDROID_STATISTICS_INFO_AVAILABLE_FACE_DETECT_MODES,
             {ANDROID_STATISTICS_FACE_DETECT_MODE_OFF, ANDROID_STATISTICS_FACE_DETECT_MODE_SIMPLE});
    setInts(info, ANDROID_STATISTICS_INFO_MAX_FACE_COUNT, {FaceDetector::kMaxFaces});
    setBytes(info, ANDROID_CONTROL_AVAILABLE_SCENE_MODES,
             {ANDROID_CONTROL_SCENE_MODE_FACE_PRIORITY});
    setBytes(info, ANDROID_CONTROL_SCENE_MODE_OVERRIDES,
             {ANDROID_CONTROL_AE_MODE_ON, ANDROID_CONTROL_AWB_MODE_AUTO,
              static_cast<uint8_t>(mHasAutofocus ? ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE
                                                 : ANDROID_CONTROL_AF_MODE_OFF)});

    // What the cameras don't have
    setBytes(info, ANDROID_FLASH_INFO_AVAILABLE, {ANDROID_FLASH_INFO_AVAILABLE_FALSE});
    setBytes(info, ANDROID_CONTROL_AVAILABLE_EFFECTS, {ANDROID_CONTROL_EFFECT_MODE_OFF});
    setBytes(info, ANDROID_COLOR_CORRECTION_AVAILABLE_ABERRATION_MODES,
             {ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF});
    setBytes(info, ANDROID_HOT_PIXEL_AVAILABLE_HOT_PIXEL_MODES, {ANDROID_HOT_PIXEL_MODE_OFF});
    setBytes(info, ANDROID_STATISTICS_INFO_AVAILABLE_HOT_PIXEL_MAP_MODES,
             {ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF});
    setBytes(info, ANDROID_STATISTICS_INFO_AVAILABLE_LENS_SHADING_MAP_MODES,
             {ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF});

    // This HAL's GPU pass
    setBytes(info, ANDROID_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES,
             {ANDROID_NOISE_REDUCTION_MODE_OFF, ANDROID_NOISE_REDUCTION_MODE_FAST,
              ANDROID_NOISE_REDUCTION_MODE_HIGH_QUALITY});
    setBytes(info, ANDROID_EDGE_AVAILABLE_EDGE_MODES,
             {ANDROID_EDGE_MODE_OFF, ANDROID_EDGE_MODE_FAST, ANDROID_EDGE_MODE_HIGH_QUALITY});
    setBytes(info, ANDROID_CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES,
             {ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF,
              ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_ON,
              ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_PREVIEW_STABILIZATION});
    // The camera service makes the zoom ratio of this and the crop region
    setFloats(info, ANDROID_SCALER_AVAILABLE_MAX_DIGITAL_ZOOM, {kMaxZoom});
    setBytes(info, ANDROID_SCALER_CROPPING_TYPE, {ANDROID_SCALER_CROPPING_TYPE_CENTER_ONLY});
}

void CameraInfo::addManualSensor(const libcamera::ControlInfoMap& controls) {
    CameraMetadata* const info = &mCharacteristics;
    const libcamera::ControlInfo& exposure = controls.at(&controls::ExposureTime);
    const libcamera::ControlInfo& gain = controls.at(&controls::AnalogueGain);
    const libcamera::ControlInfo& duration = controls.at(&controls::FrameDurationLimits);

    setLongs(info, ANDROID_SENSOR_INFO_EXPOSURE_TIME_RANGE,
             {exposure.min().get<int32_t>() * 1000LL, exposure.max().get<int32_t>() * 1000LL});
    setLongs(info, ANDROID_SENSOR_INFO_MAX_FRAME_DURATION,
             {std::max(duration.max().get<int64_t>(),
                       static_cast<int64_t>(exposure.max().get<int32_t>())) *
              1000});
    const auto maxSensitivity = static_cast<int32_t>(gain.max().get<float>() * kBaseSensitivity);
    setInts(info, ANDROID_SENSOR_INFO_SENSITIVITY_RANGE,
            {static_cast<int32_t>(std::ceil(gain.min().get<float>() * kBaseSensitivity)),
             maxSensitivity});
    // There is no digital gain
    setInts(info, ANDROID_SENSOR_MAX_ANALOG_SENSITIVITY, {maxSensitivity});
    setBytes(info, ANDROID_CONTROL_AE_AVAILABLE_MODES,
             {ANDROID_CONTROL_AE_MODE_OFF, ANDROID_CONTROL_AE_MODE_ON});
}

void CameraInfo::addManualPostProcessing() {
    CameraMetadata* const info = &mCharacteristics;
    setBytes(info, ANDROID_CONTROL_AWB_AVAILABLE_MODES,
             {ANDROID_CONTROL_AWB_MODE_OFF, ANDROID_CONTROL_AWB_MODE_AUTO,
              ANDROID_CONTROL_AWB_MODE_INCANDESCENT, ANDROID_CONTROL_AWB_MODE_FLUORESCENT,
              ANDROID_CONTROL_AWB_MODE_DAYLIGHT, ANDROID_CONTROL_AWB_MODE_CLOUDY_DAYLIGHT});
    if (mHasManualSensor) {
        setBytes(info, ANDROID_CONTROL_AVAILABLE_MODES,
                 {ANDROID_CONTROL_MODE_OFF, ANDROID_CONTROL_MODE_AUTO,
                  ANDROID_CONTROL_MODE_USE_SCENE_MODE});
    }
    setBytes(info, ANDROID_TONEMAP_AVAILABLE_TONE_MAP_MODES,
             {ANDROID_TONEMAP_MODE_CONTRAST_CURVE, ANDROID_TONEMAP_MODE_FAST,
              ANDROID_TONEMAP_MODE_HIGH_QUALITY, ANDROID_TONEMAP_MODE_GAMMA_VALUE,
              ANDROID_TONEMAP_MODE_PRESET_CURVE});
    setInts(info, ANDROID_TONEMAP_MAX_CURVE_POINTS, {kMaxToneCurvePoints});
    setBytes(info, ANDROID_SHADING_AVAILABLE_MODES,
             {ANDROID_SHADING_MODE_OFF, ANDROID_SHADING_MODE_FAST,
              ANDROID_SHADING_MODE_HIGH_QUALITY});
    setInts(info, ANDROID_LENS_INFO_SHADING_MAP_SIZE,
            {kShadingMapSize.width, kShadingMapSize.height});
    setBytes(info, ANDROID_STATISTICS_INFO_AVAILABLE_LENS_SHADING_MAP_MODES,
             {ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF,
              ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_ON});
}

void CameraInfo::addRawFrames() {
    CameraMetadata* const info = &mCharacteristics;
    setBytes(info, ANDROID_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT,
             {colorFiltersOf(mModes.rawFormat).value()});
    setInts(info, ANDROID_SENSOR_INFO_WHITE_LEVEL, {kRawWhiteLevel});
    setInts(info, ANDROID_SENSOR_BLACK_LEVEL_PATTERN, std::vector<int32_t>(4, kRawBlackLevel));
    setBytes(info, ANDROID_SENSOR_INFO_LENS_SHADING_APPLIED,
             {ANDROID_SENSOR_INFO_LENS_SHADING_APPLIED_FALSE});
    // Android wants FAST of cameras with raw frames. libcamera has no
    // correction, so that it is the same as OFF.
    setBytes(info, ANDROID_HOT_PIXEL_AVAILABLE_HOT_PIXEL_MODES,
             {ANDROID_HOT_PIXEL_MODE_OFF, ANDROID_HOT_PIXEL_MODE_FAST});
    // There is no gain that only the processed pictures get
    setInts(info, ANDROID_CONTROL_POST_RAW_SENSITIVITY_BOOST_RANGE,
            {kPostRawSensitivityBoost, kPostRawSensitivityBoost});

    // The neutral point of each frame has the module's own differences
    constexpr Matrix kIdentity = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const DngColors incandescent = dngColors(mModule.incandescent, kWhiteA);
    setBytes(info, ANDROID_SENSOR_REFERENCE_ILLUMINANT1,
             {ANDROID_SENSOR_REFERENCE_ILLUMINANT1_STANDARD_A});
    setMatrix(info, ANDROID_SENSOR_COLOR_TRANSFORM1, incandescent.colorTransform);
    setMatrix(info, ANDROID_SENSOR_FORWARD_MATRIX1, incandescent.forwardMatrix);
    setMatrix(info, ANDROID_SENSOR_CALIBRATION_TRANSFORM1, kIdentity);
    const DngColors daylight = dngColors(mModule.daylight, kWhiteD50);
    setBytes(info, ANDROID_SENSOR_REFERENCE_ILLUMINANT2,
             {ANDROID_SENSOR_REFERENCE_ILLUMINANT1_D50});
    setMatrix(info, ANDROID_SENSOR_COLOR_TRANSFORM2, daylight.colorTransform);
    setMatrix(info, ANDROID_SENSOR_FORWARD_MATRIX2, daylight.forwardMatrix);
    setMatrix(info, ANDROID_SENSOR_CALIBRATION_TRANSFORM2, kIdentity);
}

void CameraInfo::addStreams() {
    CameraMetadata* const info = &mCharacteristics;

    std::vector<int32_t> configurations;
    std::vector<int64_t> minDurations;
    std::vector<int64_t> stallDurations;
    const auto add = [&](int32_t format, Size size, int64_t minDuration, int64_t stall) {
        configurations.insert(configurations.end(),
                              {format, size.width, size.height,
                               ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT});
        minDurations.insert(minDurations.end(), {format, size.width, size.height, minDuration});
        stallDurations.insert(stallDurations.end(), {format, size.width, size.height, stall});
    };
    for (const int32_t format : {HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED,
                                 HAL_PIXEL_FORMAT_YCBCR_420_888, HAL_PIXEL_FORMAT_BLOB}) {
        for (const Size size : mStreamSizes) {
            add(format, size, kMinFrameDurationNs,
                format == HAL_PIXEL_FORMAT_BLOB ? kJpegStallNs : 0);
        }
    }
    if (mHasRawFrames) add(HAL_PIXEL_FORMAT_RAW16, mPixelArray, kRawFrameDurationNs, 0);
    setInts(info, ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, configurations);
    setLongs(info, ANDROID_SCALER_AVAILABLE_MIN_FRAME_DURATIONS, minDurations);
    setLongs(info, ANDROID_SCALER_AVAILABLE_STALL_DURATIONS, stallDurations);

    // As much as the picture without compression, and Exif's segment
    const Size largest = mStreamSizes.front();
    setInts(info, ANDROID_JPEG_MAX_SIZE,
            {largest.width * largest.height * 3 / 2 + 64 * 1024 +
             static_cast<int32_t>(sizeof(CameraBlob))});
    setInts(info, ANDROID_JPEG_AVAILABLE_THUMBNAIL_SIZES,
            {0, 0, 160, 120, 256, 144, 320, 180, 320, 240});
}

void CameraInfo::addKeys() {
    const std::vector<int32_t> requestKeys = tagsOf(defaultSettings(RequestTemplate::PREVIEW));
    setInts(&mCharacteristics, ANDROID_REQUEST_AVAILABLE_REQUEST_KEYS, requestKeys);

    std::vector<int32_t> resultKeys = requestKeys;
    resultKeys.insert(resultKeys.end(),
                      {ANDROID_CONTROL_AE_STATE, ANDROID_CONTROL_AF_STATE,
                       ANDROID_CONTROL_AWB_STATE, ANDROID_FLASH_STATE, ANDROID_LENS_APERTURE,
                       ANDROID_LENS_FILTER_DENSITY, ANDROID_LENS_FOCAL_LENGTH, ANDROID_LENS_STATE,
                       ANDROID_REQUEST_PIPELINE_DEPTH, ANDROID_SENSOR_EXPOSURE_TIME,
                       ANDROID_SENSOR_FRAME_DURATION, ANDROID_SENSOR_SENSITIVITY,
                       ANDROID_SENSOR_ROLLING_SHUTTER_SKEW, ANDROID_SENSOR_TIMESTAMP,
                       ANDROID_STATISTICS_FACE_RECTANGLES, ANDROID_STATISTICS_FACE_SCORES,
                       ANDROID_STATISTICS_SCENE_FLICKER});
    if (hasFocusDistance()) resultKeys.push_back(ANDROID_LENS_FOCUS_RANGE);
    if (mHasManualPostProcessing) resultKeys.push_back(ANDROID_STATISTICS_LENS_SHADING_MAP);
    if (mHasRawFrames) {
        resultKeys.insert(resultKeys.end(),
                          {ANDROID_SENSOR_GREEN_SPLIT, ANDROID_SENSOR_NEUTRAL_COLOR_POINT,
                           ANDROID_SENSOR_NOISE_PROFILE});
    }
    std::sort(resultKeys.begin(), resultKeys.end());
    resultKeys.erase(std::unique(resultKeys.begin(), resultKeys.end()), resultKeys.end());
    setInts(&mCharacteristics, ANDROID_REQUEST_AVAILABLE_RESULT_KEYS, resultKeys);
    // The settings that a session is best started with
    setInts(&mCharacteristics, ANDROID_REQUEST_AVAILABLE_SESSION_KEYS,
            {ANDROID_CONTROL_AE_TARGET_FPS_RANGE});

    std::vector<int32_t> keys = tagsOf(mCharacteristics);
    keys.push_back(ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS);
    setInts(&mCharacteristics, ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS, keys);
}

CameraMetadata CameraInfo::defaultSettings(RequestTemplate type) const {
    uint8_t intent;
    bool video = false;
    bool still = false;
    bool manual = false;
    switch (type) {
        case RequestTemplate::PREVIEW:
            intent = ANDROID_CONTROL_CAPTURE_INTENT_PREVIEW;
            break;
        case RequestTemplate::STILL_CAPTURE:
            intent = ANDROID_CONTROL_CAPTURE_INTENT_STILL_CAPTURE;
            still = true;
            break;
        case RequestTemplate::VIDEO_RECORD:
            intent = ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_RECORD;
            video = true;
            break;
        case RequestTemplate::VIDEO_SNAPSHOT:
            intent = ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_SNAPSHOT;
            video = true;
            break;
        case RequestTemplate::MANUAL:
            if (!mHasManualSensor || !mHasManualPostProcessing) return {};
            intent = ANDROID_CONTROL_CAPTURE_INTENT_MANUAL;
            manual = true;
            break;
        default:
            // No reprocessing
            return {};
    }

    CameraMetadata settings;
    setBytes(&settings, ANDROID_REQUEST_TYPE, {ANDROID_REQUEST_TYPE_CAPTURE});
    setInts(&settings, ANDROID_REQUEST_ID, {0});

    setBytes(&settings, ANDROID_CONTROL_CAPTURE_INTENT, {intent});
    setBytes(&settings, ANDROID_CONTROL_MODE,
             {static_cast<uint8_t>(manual ? ANDROID_CONTROL_MODE_OFF : ANDROID_CONTROL_MODE_AUTO)});
    setBytes(&settings, ANDROID_CONTROL_EFFECT_MODE, {ANDROID_CONTROL_EFFECT_MODE_OFF});
    setBytes(&settings, ANDROID_CONTROL_SCENE_MODE, {ANDROID_CONTROL_SCENE_MODE_FACE_PRIORITY});
    setBytes(&settings, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE,
             {ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF});

    setBytes(&settings, ANDROID_CONTROL_AE_MODE,
             {static_cast<uint8_t>(manual ? ANDROID_CONTROL_AE_MODE_OFF
                                          : ANDROID_CONTROL_AE_MODE_ON)});
    setInts(&settings, ANDROID_CONTROL_AE_REGIONS, {0, 0, 0, 0, 0});
    setBytes(&settings, ANDROID_CONTROL_AE_LOCK, {ANDROID_CONTROL_AE_LOCK_OFF});
    setBytes(&settings, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER,
             {ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE});
    setBytes(&settings, ANDROID_CONTROL_AE_ANTIBANDING_MODE,
             {ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO});
    setInts(&settings, ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, {0});
    setInts(&settings, ANDROID_CONTROL_AE_TARGET_FPS_RANGE, {video ? kMaxFps : kMinFps, kMaxFps});

    setBytes(&settings, ANDROID_CONTROL_AWB_MODE,
             {static_cast<uint8_t>(manual ? ANDROID_CONTROL_AWB_MODE_OFF
                                          : ANDROID_CONTROL_AWB_MODE_AUTO)});
    setBytes(&settings, ANDROID_CONTROL_AWB_LOCK, {ANDROID_CONTROL_AWB_LOCK_OFF});

    uint8_t afMode = ANDROID_CONTROL_AF_MODE_OFF;
    if (mHasAutofocus && !manual) {
        afMode = video ? ANDROID_CONTROL_AF_MODE_CONTINUOUS_VIDEO
                       : ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE;
    }
    setBytes(&settings, ANDROID_CONTROL_AF_MODE, {afMode});
    setBytes(&settings, ANDROID_CONTROL_AF_TRIGGER, {ANDROID_CONTROL_AF_TRIGGER_IDLE});

    if (mHasAutofocus) setInts(&settings, ANDROID_CONTROL_AF_REGIONS, {0, 0, 0, 0, 0});
    if (hasFocusDistance()) setFloats(&settings, ANDROID_LENS_FOCUS_DISTANCE, {0.0f});

    if (mHasManualSensor) {
        // For when an app turns the automatic exposure off: an indoor picture
        setLongs(&settings, ANDROID_SENSOR_EXPOSURE_TIME, {kSecondNs / 60});
        setLongs(&settings, ANDROID_SENSOR_FRAME_DURATION, {kMinFrameDurationNs});
        setInts(&settings, ANDROID_SENSOR_SENSITIVITY,
                {static_cast<int32_t>(4 * kBaseSensitivity)});
        // libcamera has a fixed level
        setBytes(&settings, ANDROID_BLACK_LEVEL_LOCK, {ANDROID_BLACK_LEVEL_LOCK_OFF});
    }
    if (mHasManualPostProcessing) {
        const auto quality = [still](uint8_t fast, uint8_t high) -> std::vector<uint8_t> {
            return {still ? high : fast};
        };
        setBytes(&settings, ANDROID_COLOR_CORRECTION_MODE,
                 quality(ANDROID_COLOR_CORRECTION_MODE_FAST,
                         ANDROID_COLOR_CORRECTION_MODE_HIGH_QUALITY));
        setFloats(&settings, ANDROID_COLOR_CORRECTION_GAINS, {1, 1, 1, 1});
        set(&settings, ANDROID_COLOR_CORRECTION_TRANSFORM,
            std::vector<camera_metadata_rational_t>{
                    {1, 1}, {0, 1}, {0, 1}, {0, 1}, {1, 1}, {0, 1}, {0, 1}, {0, 1}, {1, 1}});
        setBytes(&settings, ANDROID_SHADING_MODE,
                 quality(ANDROID_SHADING_MODE_FAST, ANDROID_SHADING_MODE_HIGH_QUALITY));
        setBytes(&settings, ANDROID_TONEMAP_MODE,
                 quality(ANDROID_TONEMAP_MODE_FAST, ANDROID_TONEMAP_MODE_HIGH_QUALITY));
        for (const uint32_t curve : {ANDROID_TONEMAP_CURVE_RED, ANDROID_TONEMAP_CURVE_GREEN,
                                     ANDROID_TONEMAP_CURVE_BLUE}) {
            setFloats(&settings, curve, srgbCurve());
        }
        setFloats(&settings, ANDROID_TONEMAP_GAMMA, {2.2f});
        setBytes(&settings, ANDROID_TONEMAP_PRESET_CURVE, {ANDROID_TONEMAP_PRESET_CURVE_SRGB});
    }

    if (mHasRawFrames) {
        setInts(&settings, ANDROID_CONTROL_POST_RAW_SENSITIVITY_BOOST, {kPostRawSensitivityBoost});
    }

    setBytes(&settings, ANDROID_FLASH_MODE, {ANDROID_FLASH_MODE_OFF});
    setBytes(&settings, ANDROID_LENS_OPTICAL_STABILIZATION_MODE,
             {ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF});
    setBytes(&settings, ANDROID_COLOR_CORRECTION_ABERRATION_MODE,
             {ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF});
    setBytes(&settings, ANDROID_HOT_PIXEL_MODE,
             {static_cast<uint8_t>(mHasRawFrames ? ANDROID_HOT_PIXEL_MODE_FAST
                                                 : ANDROID_HOT_PIXEL_MODE_OFF)});
    setInts(&settings, ANDROID_SENSOR_TEST_PATTERN_MODE, {ANDROID_SENSOR_TEST_PATTERN_MODE_OFF});
    setBytes(&settings, ANDROID_STATISTICS_FACE_DETECT_MODE,
             {ANDROID_STATISTICS_FACE_DETECT_MODE_OFF});
    setBytes(&settings, ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE,
             {ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF});
    setBytes(&settings, ANDROID_STATISTICS_LENS_SHADING_MAP_MODE,
             {ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF});

    setBytes(&settings, ANDROID_NOISE_REDUCTION_MODE,
             {static_cast<uint8_t>(still ? ANDROID_NOISE_REDUCTION_MODE_HIGH_QUALITY
                                         : ANDROID_NOISE_REDUCTION_MODE_FAST)});
    setBytes(&settings, ANDROID_EDGE_MODE,
             {static_cast<uint8_t>(still ? ANDROID_EDGE_MODE_HIGH_QUALITY
                                         : ANDROID_EDGE_MODE_FAST)});
    setInts(&settings, ANDROID_SCALER_CROP_REGION, {0, 0, mActiveArray.width, mActiveArray.height});

    setBytes(&settings, ANDROID_JPEG_QUALITY, {95});
    setBytes(&settings, ANDROID_JPEG_THUMBNAIL_QUALITY, {90});
    setInts(&settings, ANDROID_JPEG_THUMBNAIL_SIZE, {320, 240});
    setInts(&settings, ANDROID_JPEG_ORIENTATION, {0});
    return settings;
}

bool CameraInfo::isSupported(const StreamConfiguration& configuration) const {
    if (configuration.operationMode != StreamConfigurationMode::NORMAL_MODE) return false;
    if (configuration.streams.empty()) return false;

    int processed = 0;
    int jpeg = 0;
    int raw = 0;
    for (const Stream& stream : configuration.streams) {
        if (stream.streamType != StreamType::OUTPUT ||
            stream.rotation != StreamRotation::ROTATION_0 || !stream.physicalCameraId.empty() ||
            stream.useCase != ScalerAvailableStreamUseCases::
                                      ANDROID_SCALER_AVAILABLE_STREAM_USE_CASES_DEFAULT ||
            stream.dynamicRangeProfile !=
                    RequestAvailableDynamicRangeProfilesMap::
                            ANDROID_REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES_MAP_STANDARD) {
            return false;
        }
        const Size size = {stream.width, stream.height};
        if (stream.format == PixelFormat::RAW16) {
            if (!mHasRawFrames || size != mPixelArray) return false;
            raw++;
            continue;
        }
        if (std::find(mStreamSizes.begin(), mStreamSizes.end(), size) == mStreamSizes.end()) {
            return false;
        }
        switch (stream.format) {
            case PixelFormat::IMPLEMENTATION_DEFINED:
            case PixelFormat::YCBCR_420_888:
                processed++;
                break;
            case PixelFormat::BLOB:
                // Not depth, HEIC or Ultra HDR
                if (stream.dataSpace != Dataspace::JFIF && stream.dataSpace != Dataspace::UNKNOWN &&
                    static_cast<int32_t>(stream.dataSpace) != HAL_DATASPACE_JFIF) {
                    return false;
                }
                jpeg++;
                break;
            default:
                return false;
        }
    }
    if (processed > kMaxProcessedStreams || jpeg > kMaxJpegStreams || raw > kMaxRawStreams) {
        return false;
    }

    const CameraMetadata parameters = fromAidl(configuration.sessionParams.metadata);
    const camera_metadata_ro_entry fps = parameters.find(ANDROID_CONTROL_AE_TARGET_FPS_RANGE);
    if (fps.count == 2 && (fps.data.i32[1] != kMaxFps ||
                           (fps.data.i32[0] != kMinFps && fps.data.i32[0] != kMaxFps))) {
        return false;
    }
    const camera_metadata_ro_entry stabilization =
            parameters.find(ANDROID_CONTROL_VIDEO_STABILIZATION_MODE);
    return stabilization.count == 0 ||
           stabilization.data.u8[0] <=
                   ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_PREVIEW_STABILIZATION;
}

Size CameraInfo::frameSizeFor(const std::vector<Stream>& streams) const {
    // The smaller frames leave out the picture's top and bottom, which only wide
    // streams don't show. Raw streams don't fit any but the largest.
    for (const Size frame : mModes.frameSizes) {
        const bool enough = std::all_of(streams.begin(), streams.end(), [&](const Stream& stream) {
            const Size size = {stream.width, stream.height};
            return fits(size, frame) && isWide(size);
        });
        if (enough) return frame;
    }
    return mActiveArray;
}

}  // namespace gts6lwifi
