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

/*
 * The sensors on the SLPI, for AOSP's sensors multi-HAL: a sub-HAL that
 * talks to Qualcomm's sensor core (Ssc.h) as stock's HAL does, over QMI.
 *
 * The sensors the sensor core has are found at start (it waits for the
 * accelerometer, which appears once the SLPI has read its registry), and each
 * becomes an Android sensor: the standard ones as their Android types (see
 * kStandard), which the framework uses as it does on any device (the
 * accelerometer for rotating the screen, the light sensor for automatic
 * brightness, significant motion for Doze, the rotation vectors and the
 * magnetic field for the compass...), and the others, which have no Android
 * type (stock's gestures and motion detectors), as vendor sensors that apps
 * can find by name: "com.qti.sensor.<data type>", with the sensor core's
 * values as they are. The lift gesture is Android's wake gesture ("Lift to
 * wake").
 *
 * The sensor core batches: a sensor with a FIFO takes Android's report
 * latency as its batch period, and its flushes wait for the core's flush
 * event. Continuous sensors also report into direct channels (shared memory
 * apps read themselves) at Android's rate levels.
 */

#define LOG_TAG "sensors-ssc"

#include "SensorsSubHal.h"

#include <errno.h>
#include <inttypes.h>
#include <stddef.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>

#include <android-base/stringprintf.h>
#include <log/log.h>

#include "Protobuf.h"

namespace gts6lwifi::sensors {

using ::android::base::StringAppendF;
using ::android::hardware::Void;
using V1_0::MetaDataEventType;
using V1_0::Result;
using V1_0::SensorFlagBits;
using V1_0::SensorStatus;
using V2_1::SensorType;

namespace {

constexpr uint32_t kContinuous = static_cast<uint32_t>(SensorFlagBits::CONTINUOUS_MODE);
constexpr uint32_t kOnChange = static_cast<uint32_t>(SensorFlagBits::ON_CHANGE_MODE);
constexpr uint32_t kOneShot = static_cast<uint32_t>(SensorFlagBits::ONE_SHOT_MODE);
constexpr uint32_t kSpecial = static_cast<uint32_t>(SensorFlagBits::SPECIAL_REPORTING_MODE);
constexpr uint32_t kWakeUp = static_cast<uint32_t>(SensorFlagBits::WAKE_UP);
constexpr uint32_t kModeMask = static_cast<uint32_t>(SensorFlagBits::MASK_REPORTING_MODE);
// A vendor sensor's reporting mode: its stream's
constexpr uint32_t kModeOfStream = UINT32_MAX;

// How long to wait for the sensor core's service, then for its sensors (the
// SLPI sets them up once it has read its registry from hexagonrpcd). Android
// waits for the HAL's sensor list before it finishes booting, so the wait
// for the accelerometer ends early once the list stops changing: with no
// accelerometer, waiting the full 15 s would make boot 10 s longer.
constexpr int kServiceTimeoutMs = 5000;
constexpr int kSensorsTimeoutMs = 10000;
constexpr int kStableRounds = 3;  // of about a second each
constexpr int kDiscoveryTimeoutMs = 1500;
// How long to look the sensors up again after the SLPI restarted: it sets
// them up again once hexagonrpcd, which init restarts too, serves it the
// registry
constexpr int kRediscoveryTimeoutMs = 30000;
// How many times in a row a stream's request is sent again after the sensor
// core refused it
constexpr int kMaxRefusals = 3;
// How long a flush waits for the sensor core's flush event before it
// completes all the same
constexpr int64_t kFlushTimeoutMs = 1000;
// A one-shot gesture's events in its first second are its initial state,
// not a gesture
constexpr int64_t kGestureSettleNs = 1000000000;

// Stock's auto_rotation algorithm's value for a tablet that lies flat
constexpr float kFlat = 255;

// The first of the sensors' handles. AOSP's HAL proxy passes any sub-HAL's
// sensor's direct reports, without the sub-HAL's index in the handle, to this
// one, which has the direct channels: none of the others' handles may be one of
// these. The dynamic sensors' count from 1.
constexpr int32_t kFirstHandle = 0x10001;

// How many of its sockets the loop handles at once
constexpr int kMaxPollEvents = 16;

// Direct report: Android's rate levels' rates, the lowest rate each takes,
// and the flags
constexpr float kDirectRates[] = {0, 50, 200, 800};
constexpr float kDirectMinRates[] = {0, 28, 110, 440};
constexpr uint32_t kDirectAshmem = static_cast<uint32_t>(SensorFlagBits::DIRECT_CHANNEL_ASHMEM);
constexpr uint32_t kDirectReportShift = static_cast<uint32_t>(V1_0::SensorFlagShift::DIRECT_REPORT);

// An event in a direct channel: sensors_event_t, as Android reads it
struct DirectEvent {
    int32_t version;
    int32_t sensor;  // the report's token
    int32_t type;
    uint32_t counter;  // written last
    int64_t timestamp;
    float data[16];
    uint32_t flags;
    uint32_t reserved[3];
};
static_assert(sizeof(DirectEvent) == 104);
static_assert(sizeof(V1_0::EventPayload) == sizeof(DirectEvent::data));

}  // namespace

struct Mapping {
    const char* data_type;
    SensorType type;
    const char* label;
    Kind kind;
    const char* calibration;  // the data type of its calibration, if any
    uint32_t mode;
    bool wakeup;
    const char* permission = "";  // that a vendor sensor's apps need, if any
    float algorithm_rate = 0;     // one of stock's algorithms: the rate it runs at
    // A vendor sensor's type, if not "com.qti.sensor.<data type>"
    const char* type_name = nullptr;
    int detection = -1;  // the persistent motion detector: what it detects
};

namespace {

// Android has no type for the ambient light's colour temperature: one after
// kVendor's, and before the other sub-HALs'
constexpr SensorType kColorTemperatureType =
        static_cast<SensorType>(static_cast<int32_t>(SensorType::DEVICE_PRIVATE_BASE) + 0x80);

// The sensor core's data types that are Android's sensors. Where two data
// types name one Android sensor (stock's names and Qualcomm's), the first
// the sensor core has is used.
const Mapping kStandard[] = {
        {"accel", SensorType::ACCELEROMETER, "Accelerometer", Kind::kVec3, nullptr, kContinuous,
         false},
        // The sensor core has no bias for it
        {"accel", SensorType::ACCELEROMETER_UNCALIBRATED, "Accelerometer (uncalibrated)",
         Kind::kVec3Uncalibrated, nullptr, kContinuous, false},
        {"gyro", SensorType::GYROSCOPE, "Gyroscope", Kind::kVec3Calibrated, "gyro_cal", kContinuous,
         false},
        {"gyro", SensorType::GYROSCOPE_UNCALIBRATED, "Gyroscope (uncalibrated)",
         Kind::kVec3Uncalibrated, "gyro_cal", kContinuous, false},
        {"mag", SensorType::MAGNETIC_FIELD, "Magnetometer", Kind::kVec3Calibrated, "mag_cal",
         kContinuous, false},
        {"mag", SensorType::MAGNETIC_FIELD_UNCALIBRATED, "Magnetometer (uncalibrated)",
         Kind::kVec3Uncalibrated, "mag_cal", kContinuous, false},
        {"ambient_light", SensorType::LIGHT, "Ambient light", Kind::kScalar, nullptr, kOnChange,
         false},
        // For the display's white balance (config_displayWhiteBalance* in the
        // framework's overlay)
        {"light_cct", kColorTemperatureType, "Ambient colour temperature", Kind::kColorTemperature,
         nullptr, kOnChange, false, "", 0, "org.gts6lwifi.sensor.color_temperature"},
        {"proximity", SensorType::PROXIMITY, "Proximity", Kind::kProximity, nullptr, kOnChange,
         true},
        {"pressure", SensorType::PRESSURE, "Pressure", Kind::kScalar, nullptr, kContinuous, false},
        {"humidity", SensorType::RELATIVE_HUMIDITY, "Humidity", Kind::kScalar, nullptr, kOnChange,
         false},
        {"ambient_temperature", SensorType::AMBIENT_TEMPERATURE, "Ambient temperature",
         Kind::kScalar, nullptr, kOnChange, false},
        {"gravity", SensorType::GRAVITY, "Gravity", Kind::kVec3, nullptr, kContinuous, false},
        {"linear_acceleration", SensorType::LINEAR_ACCELERATION, "Linear acceleration", Kind::kVec3,
         nullptr, kContinuous, false},
        {"gravity", SensorType::LINEAR_ACCELERATION, "Linear acceleration", Kind::kVec3Second,
         nullptr, kContinuous, false},
        {"rotv", SensorType::ROTATION_VECTOR, "Rotation vector", Kind::kRotation, nullptr,
         kContinuous, false},
        {"game_rv", SensorType::GAME_ROTATION_VECTOR, "Game rotation vector", Kind::kRotation,
         nullptr, kContinuous, false},
        {"geomag_rv", SensorType::GEOMAGNETIC_ROTATION_VECTOR, "Geomagnetic rotation vector",
         Kind::kRotation, nullptr, kContinuous, false},
        // Android rotates the screen by it, instead of by the accelerometer
        {"auto_rotation", SensorType::DEVICE_ORIENTATION, "Device orientation", Kind::kOrientation,
         nullptr, kOnChange, false, "", 10},
        {"sig_motion", SensorType::SIGNIFICANT_MOTION, "Significant motion", Kind::kTrigger,
         nullptr, kOneShot, true},
        {"smd", SensorType::SIGNIFICANT_MOTION, "Significant motion", Kind::kTrigger, nullptr,
         kOneShot, true},
        // Not wake-up sensors, as these are the ones apps get by default
        {"psmd", SensorType::STATIONARY_DETECT, "Stationary detector", Kind::kTrigger, nullptr,
         kOneShot, false, "", 0, nullptr, 0},
        {"psmd", SensorType::MOTION_DETECT, "Motion detector", Kind::kTrigger, nullptr, kOneShot,
         false, "", 0, nullptr, 1},
        {"step_detect", SensorType::STEP_DETECTOR, "Step detector", Kind::kTrigger, nullptr,
         kSpecial, false},
        {"step_detector", SensorType::STEP_DETECTOR, "Step detector", Kind::kTrigger, nullptr,
         kSpecial, false},
        {"pedometer", SensorType::STEP_COUNTER, "Step counter", Kind::kStepCounter, nullptr,
         kOnChange, false},
        {"step_counter", SensorType::STEP_COUNTER, "Step counter", Kind::kStepCounter, nullptr,
         kOnChange, false},
        {"tilt_ss", SensorType::TILT_DETECTOR, "Tilt detector", Kind::kTrigger, nullptr, kSpecial,
         true},
        {"tilt", SensorType::TILT_DETECTOR, "Tilt detector", Kind::kTrigger, nullptr, kSpecial,
         true},
        // Stock has a gesture for it (pickup, below), of which the tablet has
        // never logged an event: go by the orientation, which works
        {"auto_rotation", SensorType::WAKE_GESTURE, "Lift to wake", Kind::kLift, nullptr, kOneShot,
         true, "", 10},
};

// The others: Qualcomm's algorithms and sensors with no Android type, and
// stock's (Samsung's sensors.ssc.so names them), as vendor sensors, of types
// from SENSOR_TYPE_DEVICE_PRIVATE_BASE in this order. Data types the sensor
// core doesn't have are left out.
//
// Qualcomm's device orientation (device_orient) stays a vendor sensor:
// stock uses Samsung's (auto_rotation, in kStandard), and the meaning of
// Qualcomm's values isn't known.
//
// Android asks apps for the permissions of the types it knows. Those that
// tell the same of the user, under a type of their own, name it here.
constexpr char kActivityPermission[] = "android.permission.ACTIVITY_RECOGNITION";
constexpr char kHeartRatePermission[] = "android.permission.health.READ_HEART_RATE";
struct VendorSensor {
    const char* data_type;
    const char* permission = "";
    float algorithm_rate = 0;  // as stock's HAL asks for it
};
const VendorSensor kVendor[] = {
        // Qualcomm's
        {"accel_cal"},
        {"sensor_temperature"},
        {"rgb"},
        {"ultra_violet"},
        {"hall"},
        {"sar"},
        {"ppg", kHeartRatePermission},
        {"heart_rate", kHeartRatePermission},
        {"thermopile"},
        {"amd"},
        {"rmd"},
        {"device_orient"},
        {"facing"},
        {"basic_gestures"},
        {"multishake"},
        {"bring_to_ear"},
        {"fmv"},
        {"dpc"},
        {"cmc"},
        {"distance_bound"},
        {"offbody_detect"},
        {"pedometer_wrist", kActivityPermission},
        {"motion_detect"},
        // Stock's
        {"light_cct"},
        {"flicker"},
        {"device_position", "", 50},
        {"putdown", "", 50},
        {"flat", "", 50},
        {"movement", "", 50},
        {"free_fall", "", 50},
        {"call_gesture"},
        {"pocket_mode"},
        {"led_cover_event"},
        {"wireless_charging_detection", "", 20},
        {"sar_backoff_motion"},
        {"step_count_alert", kActivityPermission, 5},
        {"any_motion_detector", "", 20},
        {"interrupt_gyro"},
        {"activity_tracker", kActivityPermission, 100},
        {"change_location_trigger", "", 16},
        {"pickup"},
        // Qualcomm's
        {"tilt_to_wake"},
};

std::vector<Mapping> AllMappings() {
    std::vector<Mapping> mappings(std::begin(kStandard), std::end(kStandard));
    int32_t type = static_cast<int32_t>(SensorType::DEVICE_PRIVATE_BASE);
    for (const VendorSensor& v : kVendor)
        mappings.push_back({v.data_type, static_cast<SensorType>(type++), nullptr,
                            v.algorithm_rate > 0 ? Kind::kBytes : Kind::kRaw, nullptr,
                            kModeOfStream, false, v.permission, v.algorithm_rate});
    return mappings;
}

const std::vector<Mapping>& Mappings() {
    static const std::vector<Mapping> mappings = AllMappings();
    return mappings;
}

std::vector<std::string> DataTypes() {
    std::vector<std::string> types;
    auto add = [&](const char* type) {
        if (type && std::find(types.begin(), types.end(), type) == types.end())
            types.push_back(type);
    };
    for (const Mapping& m : Mappings()) {
        add(m.data_type);
        add(m.calibration);
    }
    return types;
}

const SscSensorInfo* FindInfo(const std::vector<SscSensorInfo>& found, const char* type) {
    if (!type) return nullptr;
    for (const SscSensorInfo& info : found)
        if (info.data_type == type) return &info;
    return nullptr;
}

bool IsContinuous(const Sensor& sensor) {
    return (sensor.info.flags & kModeMask) == kContinuous;
}

bool IsOnChange(const Sensor& sensor) {
    return (sensor.info.flags & kModeMask) == kOnChange;
}

bool IsOneShot(const Sensor& sensor) {
    return (sensor.info.flags & kModeMask) == kOneShot;
}

bool IsWakeUp(const Sensor& sensor) {
    return (sensor.info.flags & kWakeUp) != 0;
}

SensorStatus ToStatus(int status) {
    switch (status) {
        case 0:
            return SensorStatus::UNRELIABLE;
        case 1:
            return SensorStatus::ACCURACY_LOW;
        case 2:
            return SensorStatus::ACCURACY_MEDIUM;
        default:
            return SensorStatus::ACCURACY_HIGH;
    }
}

int64_t MonotonicMs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

// A report latency as a batch period, for a sensor that batches
uint32_t BatchPeriodUs(const Sensor& sensor) {
    if (sensor.info.fifoMaxEventCount == 0 || sensor.latency_ns <= 0) return 0;
    return static_cast<uint32_t>(std::min<int64_t>(sensor.latency_ns / 1000, UINT32_MAX));
}

// A standard physical sensor's configuration event (sns_std_sensor's,
// { 1 sample rate (float), ... }), which algorithms' own messages may share
// the ID of
bool IsConfigEvent(const SscEvent& event) {
    if (event.msg_id != kMsgConfigEvent) return false;
    ProtoReader reader(event.payload);
    ProtoField field;
    while (reader.Next(&field))
        if (field.number == 1) return field.type == WireType::kFixed32;
    return false;
}

// The values of an event of stock's algorithms, a byte each
std::string_view FirstBytes(const SscEvent& event) {
    ProtoReader reader(event.payload);
    ProtoField field;
    while (reader.Next(&field))
        if (field.type == WireType::kLength) return field.bytes;
    return {};
}

std::string Hex(std::string_view bytes, size_t max) {
    std::string s;
    for (size_t i = 0; i < bytes.size() && i < max; i++)
        StringAppendF(&s, "%02x", static_cast<uint8_t>(bytes[i]));
    if (bytes.size() > max) s += "...";
    return s;
}

}  // namespace

SensorsSubHal::SensorsSubHal() {
    Discover();
    if (sensors_.empty()) return;
    wake_.reset(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
    epoll_.reset(epoll_create1(EPOLL_CLOEXEC));
    // Streams are polled as they open (PollStreamLocked)
    epoll_event wake_event = {.events = EPOLLIN, .data = {.ptr = &wake_}};
    epoll_event watcher_event = {.events = EPOLLIN, .data = {.ptr = &watcher_}};
    if (epoll_ctl(epoll_.get(), EPOLL_CTL_ADD, wake_.get(), &wake_event) != 0 ||
        epoll_ctl(epoll_.get(), EPOLL_CTL_ADD, watcher_.fd(), &watcher_event) != 0) {
        ALOGE("Can't poll the sensor core: %s", strerror(errno));
        sensors_.clear();
        return;
    }
    thread_ = std::thread(&SensorsSubHal::Loop, this);
}

SensorsSubHal::~SensorsSubHal() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    if (thread_.joinable()) {
        Wake();
        thread_.join();
    }
}

void SensorsSubHal::Discover() {
    if (!watcher_.Open() || !watcher_.WaitForService(&service_, kServiceTimeoutMs)) {
        ALOGE("The sensor core's service (QRTR %u) isn't there: no sensors", kSscService);
        return;
    }
    service_up_ = true;
    sleep_state_shared_ = SleepStateShared();
    if (!sleep_state_shared_)
        ALOGW("The SLPI isn't told when the tablet sleeps: all sensors' events wake it");

    const std::vector<std::string> types = DataTypes();
    int64_t deadline = MonotonicMs() + kSensorsTimeoutMs;
    std::vector<SscSensorInfo> found;
    int stable = 0;
    for (;;) {
        // The service may have restarted meanwhile
        SscService service;
        while (watcher_.Read(&service) == SscServiceWatcher::Change::kUp) service_ = service;

        std::vector<SscSensorInfo> now = DiscoverSensors(service_, types, kDiscoveryTimeoutMs);
        stable = !now.empty() && now.size() == found.size() ? stable + 1 : 0;
        found = std::move(now);
        if (FindInfo(found, "accel") || stable >= kStableRounds || MonotonicMs() > deadline) break;
        ALOGI("No accelerometer yet (%zu of the sensor core's sensors); waiting for the SLPI "
              "to read its registry",
              found.size());
        sleep(1);
    }
    if (FindInfo(found, "accel")) {
        // The algorithms register once the sensors they use have
        sleep(1);
        std::vector<SscSensorInfo> again = DiscoverSensors(service_, types, kDiscoveryTimeoutMs);
        if (again.size() > found.size()) found = std::move(again);
    } else {
        ALOGE("The sensor core has no accelerometer: is hexagonrpcd serving the SLPI?");
    }
    BuildSensors(found);
}

void SensorsSubHal::BuildSensors(const std::vector<SscSensorInfo>& found) {
    auto stream_for = [&](const SscSensorInfo* info, int detection = -1) -> Stream* {
        if (!info) return nullptr;
        for (auto& stream : streams_)
            if (stream->info.suid == info->suid && stream->detection == detection)
                return stream.get();
        streams_.push_back(std::make_unique<Stream>());
        streams_.back()->info = *info;
        streams_.back()->detection = detection;
        return streams_.back().get();
    };
    const SscSensorInfo* accel = FindInfo(found, "accel");

    std::set<SensorType> types;
    for (const Mapping& m : Mappings()) {
        const SscSensorInfo* info = FindInfo(found, m.data_type);
        if (!info || types.count(m.type)) continue;
        const SscSensorInfo* cal = FindInfo(found, m.calibration);
        if (m.kind == Kind::kVec3Uncalibrated && m.calibration && !cal) continue;
        if (!info->available) ALOGW("%s: the sensor core says it isn't available", m.data_type);
        types.insert(m.type);

        auto sensor = std::make_unique<Sensor>();
        sensor->mapping = &m;
        sensor->stream = stream_for(info, m.detection);
        sensor->calibration = stream_for(cal);
        sensor->stream->algorithm_rate = m.algorithm_rate;

        uint32_t mode = m.mode;
        bool wakeup = m.wakeup;
        if (mode == kModeOfStream) {
            mode = info->stream_type == kStreamContinuous ? kContinuous
                   : info->stream_type == kStreamOnChange ? kOnChange
                                                          : kOneShot;
            // Android's one-shot sensors wake the processor
            wakeup = mode == kOneShot;
        }

        // Rates: the sensor's own, or (an algorithm that doesn't say) the
        // accelerometer's, which it runs from
        std::vector<float> rates = info->rates;
        bool streams = info->stream_type == kStreamContinuous || mode == kContinuous;
        if (rates.empty() && accel && streams) rates = accel->rates;
        if (rates.empty() && streams) rates = {1.0f, 50.0f};
        if (!rates.empty()) {
            sensor->min_rate = *std::min_element(rates.begin(), rates.end());
            sensor->max_rate = *std::max_element(rates.begin(), rates.end());
        }

        float max_range = 0;
        if (info->has_selected_range)
            max_range = std::max(std::fabs(info->selected_range.first),
                                 std::fabs(info->selected_range.second));
        else
            for (const auto& [min, max] : info->ranges)
                max_range = std::max({max_range, std::fabs(min), std::fabs(max)});
        if (max_range <= 0) {
            switch (m.kind) {
                case Kind::kVec3:
                case Kind::kVec3Second:  // gravity and linear acceleration: the accelerometer's
                    max_range = 4 * 9.80665f;
                    if (accel && accel->has_selected_range)
                        max_range = std::fabs(accel->selected_range.second);
                    break;
                case Kind::kColorTemperature:
                    max_range = 65535;
                    break;
                case Kind::kProximity:
                    max_range = 5;
                    break;
                case Kind::kOrientation:
                    max_range = 3;
                    break;
                case Kind::kStepCounter:
                    max_range = 1e9f;
                    break;
                default:
                    max_range = 1;
            }
        }
        float resolution = info->selected_resolution > 0 ? info->selected_resolution
                           : !info->resolutions.empty()  ? info->resolutions.front()
                                                         : 0;
        if (resolution <= 0) {
            resolution = m.kind == Kind::kRotation ? 1e-6f
                         : m.kind == Kind::kTrigger || m.kind == Kind::kStepCounter ||
                                         m.kind == Kind::kProximity ||
                                         m.kind == Kind::kOrientation || m.kind == Kind::kLift
                                 ? 1.0f
                                 : 0.01f;
        }

        V2_1::SensorInfo& si = sensor->info;
        si.sensorHandle = kFirstHandle + static_cast<int32_t>(sensors_.size());
        std::string name = info->name.empty() ? m.data_type : info->name;
        if (m.label)
            name += std::string(" ") + m.label;
        else if (name != m.data_type)
            name += std::string(" (") + m.data_type + ")";
        si.name = name;
        si.vendor = info->vendor.empty() ? "Qualcomm" : info->vendor;
        si.version = static_cast<int32_t>(std::clamp<int64_t>(info->version, 1, INT32_MAX));
        si.type = m.type;
        bool vendor = m.type >= SensorType::DEVICE_PRIVATE_BASE;
        si.typeAsString = m.type_name ? m.type_name
                          : vendor    ? std::string("com.qti.sensor.") + m.data_type
                                      : "";
        si.maxRange = max_range;
        si.resolution = resolution;
        float current_ua = info->active_current_ua + (cal ? cal->active_current_ua : 0);
        si.power = current_ua > 0 ? current_ua / 1000 : 0.1f;
        switch (mode) {
            case kContinuous:
                si.minDelay = static_cast<int32_t>(1e6f / sensor->max_rate);
                si.maxDelay = static_cast<int32_t>(1e6f / sensor->min_rate);
                break;
            case kOnChange:
                si.minDelay =
                        sensor->max_rate > 0 ? static_cast<int32_t>(1e6f / sensor->max_rate) : 0;
                si.maxDelay =
                        sensor->min_rate > 0 ? static_cast<int32_t>(1e6f / sensor->min_rate) : 0;
                break;
            case kOneShot:
                si.minDelay = -1;
                si.maxDelay = 0;
                break;
            default:
                si.minDelay = 0;
                si.maxDelay = 0;
        }
        // A streaming sensor with a FIFO batches, in the sensor core's
        // buffer; it shares the FIFO with the others
        si.fifoReservedEventCount = 0;
        si.fifoMaxEventCount =
                mode == kContinuous && info->fifo_size > 0
                        ? static_cast<uint32_t>(std::min<int64_t>(info->fifo_size, INT32_MAX))
                        : 0;
        si.requiredPermission = m.permission;
        si.flags = mode | (wakeup ? kWakeUp : 0);
        // Direct report, at the rate levels its rates reach
        if (mode == kContinuous && !vendor) {
            for (int level = 3; level > 0; level--) {
                if (sensor->max_rate >= kDirectMinRates[level]) {
                    sensor->direct_level_max = level;
                    break;
                }
            }
            if (sensor->direct_level_max > 0) {
                auto level = static_cast<uint32_t>(sensor->direct_level_max);
                si.flags |= kDirectAshmem | level << kDirectReportShift;
            }
        }
        sensor->rate = sensor->min_rate;

        ALOGI("Sensor %d: %s, type %d (%s)%s", si.sensorHandle, si.name.c_str(),
              static_cast<int>(si.type), m.data_type, cal ? ", calibrated" : "");
        sensor->stream->sensors.push_back(sensor.get());
        if (sensor->calibration) sensor->calibration->is_calibration = true;
        sensors_.push_back(std::move(sensor));
    }
    ALOGI("%zu Android sensors from %zu of the sensor core's", sensors_.size(), found.size());
}

Sensor* SensorsSubHal::FindSensor(int32_t handle) {
    if (handle < kFirstHandle) return nullptr;
    const size_t index = static_cast<size_t>(handle - kFirstHandle);
    return index < sensors_.size() ? sensors_[index].get() : nullptr;
}

// Only wake-up sensors' events wake the tablet: others' wait in the sensor
// core until something else does
SscDelivery SensorsSubHal::Delivery(const Stream& stream) const {
    return stream.wakeup || !sleep_state_shared_ ? SscDelivery::kWakeup : SscDelivery::kNoWakeup;
}

// Has the loop poll a stream's client (EPOLL_CTL_ADD), or changes how it
// does (EPOLL_CTL_MOD); it stops as the client closes. The tablet can't
// suspend from the arrival of a wake-up sensor's event (EPOLLWAKEUP) until
// the loop polls again, by when Post() has handed it on with a wakelock.
bool SensorsSubHal::PollStreamLocked(Stream* stream, int op) {
    epoll_event event = {.events = EPOLLIN, .data = {.ptr = stream}};
    if (stream->wakeup) event.events |= EPOLLWAKEUP;
    if (epoll_ctl(epoll_.get(), op, stream->client->fd(), &event) == 0) return true;
    ALOGE("%s: can't poll its client: %s", stream->info.data_type.c_str(), strerror(errno));
    return false;
}

// Starts, changes or stops a stream for what its Android sensors need: the
// highest rate they ask for (their direct reports' too), and the shortest
// batch period (none for a direct report)
void SensorsSubHal::UpdateStreamLocked(Stream* stream) {
    bool wanted = false;
    bool wakeup = false;
    float rate = 0;
    uint32_t batch_us = UINT32_MAX;
    for (const auto& sensor : sensors_) {
        if (sensor->stream != stream && sensor->calibration != stream) continue;
        float direct_rate = DirectRateLocked(sensor.get());
        if (!sensor->enabled && direct_rate <= 0) continue;
        wanted = true;
        if (sensor->stream != stream) continue;
        if (sensor->enabled) {
            rate = std::max(rate, sensor->rate);
            batch_us = std::min(batch_us, BatchPeriodUs(*sensor));
            wakeup |= IsWakeUp(*sensor);
        }
        if (direct_rate > 0) {
            rate = std::max(rate, direct_rate);
            batch_us = 0;
        }
    }
    if (batch_us == UINT32_MAX || stream->is_calibration || stream->no_batching) batch_us = 0;
    if (!service_up_) {
        stream->active = false;
        return;
    }
    if (!wanted) {
        if (stream->active && stream->client)
            stream->client->Send(stream->info.suid, kMsgDisableRequest);
        stream->active = false;
        return;
    }
    if (stream->algorithm_rate > 0) {
        rate = stream->algorithm_rate;
        batch_us = 0;
    } else if (stream->info.stream_type == kStreamContinuous) {
        // A calibration runs at its slowest
        const auto& rates = stream->info.rates;
        if (rate <= 0) rate = rates.empty() ? 1.0f : *std::min_element(rates.begin(), rates.end());
    } else {
        rate = 0;
        batch_us = 0;
    }
    if (stream->active && rate == stream->rate && batch_us == stream->batch_us &&
        wakeup == stream->wakeup)
        return;
    // While its sensors are looked up again, the sensor core refuses
    // requests: Rediscover() streams what is wanted once they are back
    if (rediscover_) return;

    int op = wakeup == stream->wakeup ? 0 : EPOLL_CTL_MOD;
    stream->wakeup = wakeup;
    if (!stream->client) {
        stream->client = std::make_unique<SscClient>(service_);
        op = EPOLL_CTL_ADD;
    }
    if ((op == EPOLL_CTL_ADD && !stream->client->Open()) || (op && !PollStreamLocked(stream, op))) {
        stream->client.reset();
        stream->active = false;
        return;
    }
    std::string request;
    uint32_t msg_id = kMsgOnChangeRequest;
    if (stream->algorithm_rate > 0) {
        request = ProtoWriter().Float(1, rate).data();
        msg_id = kMsgAlgorithmRequest;
    } else if (stream->detection >= 0) {
        request = ProtoWriter().Varint(1, stream->detection).data();
        msg_id = kMsgDetectionRequest;
    } else if (stream->info.stream_type == kStreamContinuous) {
        request = ProtoWriter().Float(1, rate).data();
        msg_id = kMsgStreamRequest;
    }
    // The step counter's count starts again with a request, also with the one
    // after the SLPI restarted: go on from the steps so far
    if (!stream->active) {
        for (const auto& sensor : sensors_)
            if (sensor->stream == stream) sensor->steps_base = sensor->steps;
    }
    if (!stream->client->Send(stream->info.suid, msg_id, request, batch_us, Delivery(*stream)))
        return;
    std::string how = rate > 0 ? android::base::StringPrintf(" at %g Hz", rate) : " its changes";
    if (batch_us > 0) StringAppendF(&how, ", batched up to %u ms", batch_us / 1000);
    ALOGI("%s: streaming%s", stream->info.data_type.c_str(), how.c_str());
    stream->active = true;
    stream->rate = rate;
    stream->batch_us = batch_us;
}

Return<void> SensorsSubHal::getSensorsList_2_1(V2_1::ISensors::getSensorsList_2_1_cb _hidl_cb) {
    std::vector<V2_1::SensorInfo> list;
    for (const auto& sensor : sensors_) list.push_back(sensor->info);
    _hidl_cb(list);
    return Void();
}

Return<Result> SensorsSubHal::setOperationMode(V1_0::OperationMode mode) {
    // No data injection: the sensor core's data can't be replaced
    return mode == V1_0::OperationMode::NORMAL ? Result::OK : Result::BAD_VALUE;
}

Return<Result> SensorsSubHal::activate(int32_t sensorHandle, bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    Sensor* sensor = FindSensor(sensorHandle);
    if (!sensor) return Result::BAD_VALUE;
    if (sensor->enabled == enabled) return Result::OK;
    sensor->enabled = enabled;
    if (enabled) {
        // Sensors that report changes report their state when activated
        sensor->has_last = false;
        sensor->was_flat = false;
        sensor->activated_ns = BoottimeNs();
    }
    UpdateStreamLocked(sensor->stream);
    if (sensor->calibration) UpdateStreamLocked(sensor->calibration);
    return Result::OK;
}

Return<Result> SensorsSubHal::batch(int32_t sensorHandle, int64_t samplingPeriodNs,
                                    int64_t maxReportLatencyNs) {
    std::lock_guard<std::mutex> lock(mutex_);
    Sensor* sensor = FindSensor(sensorHandle);
    if (!sensor) return Result::BAD_VALUE;
    if (sensor->max_rate > 0) {
        float rate = samplingPeriodNs > 0 ? 1e9f / static_cast<float>(samplingPeriodNs)
                                          : sensor->max_rate;
        sensor->rate = std::clamp(rate, sensor->min_rate, sensor->max_rate);
    }
    sensor->latency_ns = std::max<int64_t>(maxReportLatencyNs, 0);
    if (sensor->enabled) UpdateStreamLocked(sensor->stream);
    return Result::OK;
}

// A batching stream's events come first: the sensor core sends them, then
// its flush event. Otherwise the flush completes on the loop, after the
// events it already has.
Return<Result> SensorsSubHal::flush(int32_t sensorHandle) {
    std::lock_guard<std::mutex> lock(mutex_);
    Sensor* sensor = FindSensor(sensorHandle);
    if (!sensor || !sensor->enabled || IsOneShot(*sensor)) return Result::BAD_VALUE;

    Stream* stream = sensor->stream;
    int64_t deadline_ms = 0;
    if (stream->active && stream->batch_us > 0 && stream->client &&
        stream->client->Send(stream->info.suid, kMsgFlushRequest, {}, 0, Delivery(*stream)))
        deadline_ms = MonotonicMs() + kFlushTimeoutMs;
    stream->flushes.push_back({sensorHandle, deadline_ms});
    Wake();
    return Result::OK;
}

Return<Result> SensorsSubHal::injectSensorData_2_1(const V2_1::Event& event) {
    // The framework's additional information (the screen's state...) is of
    // no use to the sensor core
    return event.sensorType == SensorType::ADDITIONAL_INFO ? Result::OK : Result::INVALID_OPERATION;
}

DirectChannel::~DirectChannel() {
    if (base) munmap(base, size);
}

DirectChannel* SensorsSubHal::FindChannel(int32_t handle) {
    for (auto& channel : channels_)
        if (channel->handle == handle) return channel.get();
    return nullptr;
}

// The rate a sensor's direct reports need, within its rates; 0 for none
float SensorsSubHal::DirectRateLocked(const Sensor* sensor) const {
    if (sensor->direct_reports == 0) return 0;
    int level = 0;
    for (const auto& channel : channels_) {
        auto it = channel->reports.find(sensor->info.sensorHandle);
        if (it != channel->reports.end()) level = std::max(level, it->second.level);
    }
    return level > 0 ? std::clamp(kDirectRates[level], sensor->min_rate, sensor->max_rate) : 0;
}

// Stops a sensor's report in a channel, or (handle -1) all of them
void SensorsSubHal::StopDirectLocked(DirectChannel* channel, int32_t sensor_handle) {
    std::vector<Sensor*> stopped;
    for (auto it = channel->reports.begin(); it != channel->reports.end();) {
        if (sensor_handle != -1 && it->first != sensor_handle) {
            ++it;
            continue;
        }
        if (Sensor* sensor = FindSensor(it->first)) {
            sensor->direct_reports--;
            stopped.push_back(sensor);
        }
        it = channel->reports.erase(it);
    }
    for (Sensor* sensor : stopped) {
        UpdateStreamLocked(sensor->stream);
        if (sensor->calibration) UpdateStreamLocked(sensor->calibration);
    }
}

// Ashmem only: gralloc buffers would need the graphics mapper
Return<void> SensorsSubHal::registerDirectChannel(
        const V1_0::SharedMemInfo& mem, V2_0::ISensors::registerDirectChannel_cb _hidl_cb) {
    const native_handle_t* handle = mem.memoryHandle.getNativeHandle();
    if (mem.type != V1_0::SharedMemType::ASHMEM ||
        mem.format != V1_0::SharedMemFormat::SENSORS_EVENT || mem.size < sizeof(DirectEvent) ||
        !handle || handle->numFds < 1) {
        _hidl_cb(Result::BAD_VALUE, -1);
        return Void();
    }

    // The mapping outlives the handle, which the caller owns
    void* base = mmap(nullptr, mem.size, PROT_READ | PROT_WRITE, MAP_SHARED, handle->data[0], 0);
    if (base == MAP_FAILED) {
        ALOGE("Can't map a direct channel's memory: %s", strerror(errno));
        _hidl_cb(Result::NO_MEMORY, -1);
        return Void();
    }
    // The reader knows an event by its counter: none yet
    memset(base, 0, mem.size);

    auto channel = std::make_unique<DirectChannel>();
    channel->base = base;
    channel->size = mem.size;
    channel->slots = mem.size / sizeof(DirectEvent);
    int32_t channel_handle;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        channel->handle = channel_handle = next_channel_++;
        channels_.push_back(std::move(channel));
    }
    _hidl_cb(Result::OK, channel_handle);
    return Void();
}

// A channel that isn't there is as good as unregistered: the interface only
// has an error for sensors without direct reports
Return<Result> SensorsSubHal::unregisterDirectChannel(int32_t channelHandle) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(channels_.begin(), channels_.end(),
                           [&](const auto& channel) { return channel->handle == channelHandle; });
    if (it == channels_.end()) return Result::OK;
    StopDirectLocked(it->get(), -1);
    channels_.erase(it);
    return Result::OK;
}

// The report's token is the sensor's handle
Return<void> SensorsSubHal::configDirectReport(int32_t sensorHandle, int32_t channelHandle,
                                               V1_0::RateLevel rate,
                                               V2_0::ISensors::configDirectReport_cb _hidl_cb) {
    Result result = Result::OK;
    int32_t token = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        DirectChannel* channel = FindChannel(channelHandle);
        Sensor* sensor = sensorHandle == -1 ? nullptr : FindSensor(sensorHandle);
        int level = static_cast<int>(rate);

        if (!channel || (sensorHandle == -1 && rate != V1_0::RateLevel::STOP) ||
            (sensorHandle != -1 && (!sensor || level < 0 || level > sensor->direct_level_max))) {
            result = Result::BAD_VALUE;
        } else if (rate == V1_0::RateLevel::STOP) {
            StopDirectLocked(channel, sensorHandle);
        } else {
            auto [report, added] = channel->reports.try_emplace(sensorHandle);
            if (added) sensor->direct_reports++;
            report->second.level = level;
            report->second.last_ns = BoottimeNs();
            UpdateStreamLocked(sensor->stream);
            if (sensor->calibration) UpdateStreamLocked(sensor->calibration);
            token = sensorHandle;
        }
    }
    _hidl_cb(result, token);
    return Void();
}

Return<Result> SensorsSubHal::initialize(const sp<IHalProxyCallback>& halProxyCallback) {
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = halProxyCallback;
    // The framework (re)started: nothing is active, and its direct channels
    // are gone
    for (auto& sensor : sensors_) {
        sensor->enabled = false;
        sensor->direct_reports = 0;
    }
    channels_.clear();
    for (auto& stream : streams_) {
        stream->flushes.clear();
        UpdateStreamLocked(stream.get());
    }
    return Result::OK;
}

Return<void> SensorsSubHal::debug(const hidl_handle& fd, const hidl_vec<hidl_string>& /* args */) {
    if (fd.getNativeHandle() == nullptr || fd->numFds < 1) return Void();
    int out = fd->data[0];
    std::lock_guard<std::mutex> lock(mutex_);
    dprintf(out, "Sensor core service: %s (QRTR %u:%u)\n", service_up_ ? "up" : "down",
            service_.node, service_.port);
    dprintf(out, "Sensor core sensors:\n");
    for (const auto& stream : streams_) {
        dprintf(out, "  %s\n", stream->info.ToString().c_str());
        if (stream->active) {
            std::string how = stream->rate > 0
                                      ? android::base::StringPrintf(" at %g Hz", stream->rate)
                                      : " its changes";
            if (stream->batch_us > 0)
                StringAppendF(&how, ", batched up to %u ms", stream->batch_us / 1000);
            if (stream->wakeup || !sleep_state_shared_) how += ", waking the tablet";
            dprintf(out, "    streaming%s\n", how.c_str());
        }
        if (stream->bias_status >= 0)
            dprintf(out, "    bias %g %g %g, accuracy %d\n", stream->bias[0], stream->bias[1],
                    stream->bias[2], stream->bias_status);
    }
    dprintf(out, "Android sensors:\n");
    for (const auto& sensor : sensors_) {
        const V2_1::SensorInfo& si = sensor->info;
        dprintf(out, "  %d %s: type %d%s%s, range %g, resolution %g, %g mA, delay %d..%d us%s",
                si.sensorHandle, si.name.c_str(), static_cast<int>(si.type),
                si.typeAsString.empty() ? "" : " ", si.typeAsString.c_str(), si.maxRange,
                si.resolution, si.power, si.minDelay, si.maxDelay,
                (si.flags & kWakeUp) ? ", wake-up" : "");
        dprintf(out, ", %s, %" PRIu64 " events", sensor->enabled ? "enabled" : "disabled",
                sensor->events);
        if (sensor->enabled && sensor->rate > 0) dprintf(out, ", %g Hz", sensor->rate);
        if (sensor->direct_reports) dprintf(out, ", %d direct reports", sensor->direct_reports);
        dprintf(out, "\n");
    }
    dprintf(out, "Direct channels: %zu\n", channels_.size());
    return Void();
}

void SensorsSubHal::Wake() {
    uint64_t one = 1;
    if (wake_.ok()) (void)!write(wake_.get(), &one, sizeof(one));
}

// The sensor core refused a stream's request: after the SLPI restarted, it
// does until it has its sensors again, and a sensor asked for as the
// service comes back would never stream again. Looks the sensors up
// again and streams again, a few times in a row at most.
void SensorsSubHal::HandleRefusalLocked(Stream* stream) {
    stream->active = false;
    // Perhaps for the batch period: ask without one from now
    if (stream->batch_us > 0 && !stream->no_batching) {
        ALOGW("%s: refused with a batch period; no batching from now",
              stream->info.data_type.c_str());
        stream->no_batching = true;
        stream->batch_us = 0;
    }
    if (++stream->refusals > kMaxRefusals) {
        ALOGE("%s: refused %d times in a row; asked again only when next changed",
              stream->info.data_type.c_str(), stream->refusals - 1);
        return;
    }
    if (!rediscover_ && service_up_) {
        rediscover_ = true;
        rediscover_until_ = MonotonicMs() + kRediscoveryTimeoutMs;
    }
}

// After the SLPI restarted: its sensors' SUIDs may have changed. Looks them
// up by data type, a round a second, until all are there or it is time,
// then streams again what was streaming.
void SensorsSubHal::Rediscover() {
    SscService service;
    std::vector<std::string> types;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!rediscover_ || !service_up_) return;
        service = service_;
        // Two streams can be of one data type: the motion detector's
        std::set<std::string> unique;
        for (const auto& stream : streams_) unique.insert(stream->info.data_type);
        types.assign(unique.begin(), unique.end());
    }
    std::vector<SscSensorInfo> found = DiscoverSensors(service, types, kDiscoveryTimeoutMs);

    std::lock_guard<std::mutex> lock(mutex_);
    if (!rediscover_ || !service_up_ || service.node != service_.node ||
        service.port != service_.port)
        return;
    size_t back = 0;
    for (auto& stream : streams_) {
        const SscSensorInfo* info = FindInfo(found, stream->info.data_type.c_str());
        if (!info) continue;
        stream->info.suid = info->suid;
        back++;
    }
    bool late = MonotonicMs() > rediscover_until_;
    if (back < streams_.size() && !late) return;
    ALOGI("Sensor core back with %zu of %zu sensors", back, streams_.size());
    rediscover_ = false;
    for (auto& stream : streams_) UpdateStreamLocked(stream.get());
}

// The sensor core's service came or went
void SensorsSubHal::HandleServiceLocked() {
    SscService service;
    SscServiceWatcher::Change change = watcher_.Read(&service);
    if (change == SscServiceWatcher::Change::kNone) return;

    // Either way, its clients are gone
    for (auto& stream : streams_) {
        stream->client.reset();
        stream->active = false;
    }
    service_up_ = change == SscServiceWatcher::Change::kUp;
    // It's back, but its sensors only once it has its registry again: look
    // them up, then stream again what was streaming (Rediscover). Asked at
    // once, they are refused.
    rediscover_ = service_up_;
    if (!service_up_) return;

    service_ = service;
    rediscover_until_ = MonotonicMs() + kRediscoveryTimeoutMs;
    for (auto& stream : streams_) {
        stream->refusals = 0;
        // It refuses any request while it starts, which says nothing of
        // batch periods
        stream->no_batching = false;
    }
}

// Reads what a stream's client has. The client may have closed since it was
// polled.
void SensorsSubHal::ReceiveLocked(Stream* stream, Events* out) {
    if (!stream->client) return;
    bool refused = false;
    auto on_event = [&](const Suid& suid, const SscEvent& event) {
        if (suid != stream->info.suid) return;
        stream->refusals = 0;
        HandleEventLocked(stream, event, out);
    };
    if (!stream->client->Receive(on_event, &refused)) {
        // Opened again when next needed
        stream->client.reset();
        stream->active = false;
    } else if (refused) {
        HandleRefusalLocked(stream);
    }
}

void SensorsSubHal::Loop() {
    // Kept from one wakeup to the next, for their buffers
    std::array<epoll_event, kMaxPollEvents> ready;
    Events events;
    for (;;) {
        Rediscover();

        int timeout_ms = -1;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            timeout_ms = FlushTimeoutLocked();
            if (rediscover_ && (timeout_ms < 0 || timeout_ms > 1000)) timeout_ms = 1000;
        }
        int count = epoll_wait(epoll_.get(), ready.data(), ready.size(), timeout_ms);
        if (count < 0) {
            if (errno != EINTR) {
                ALOGE("epoll_wait: %s", strerror(errno));
                sleep(1);
            }
            continue;
        }

        events.normal.clear();
        events.wakeup.clear();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            for (int i = 0; i < count; i++) {
                void* source = ready[i].data.ptr;
                if (source == &wake_) {
                    uint64_t wakes;
                    (void)!read(wake_.get(), &wakes, sizeof(wakes));
                } else if (source == &watcher_) {
                    HandleServiceLocked();
                } else {
                    ReceiveLocked(static_cast<Stream*>(source), &events);
                }
            }
            for (auto& stream : streams_) CompleteFlushesLocked(stream.get(), false, &events);
        }
        Post(&events);
    }
}

// Completes flushes in order: those not asked of the sensor core, those
// whose time is up, and (flushed) the first asked of it, whose flush event
// came
void SensorsSubHal::CompleteFlushesLocked(Stream* stream, bool flushed, Events* out) {
    int64_t now = MonotonicMs();
    size_t done = 0;
    for (; done < stream->flushes.size(); done++) {
        const PendingFlush& flush = stream->flushes[done];
        if (flush.deadline_ms > now) {
            if (!flushed) break;
            flushed = false;  // a flush event per flush asked
        }
        V2_1::Event event = {};
        event.sensorHandle = flush.handle;
        event.sensorType = SensorType::META_DATA;
        event.u.meta.what = MetaDataEventType::META_DATA_FLUSH_COMPLETE;
        // After the sensor's events, on the same path
        const Sensor* sensor = FindSensor(flush.handle);
        (sensor && IsWakeUp(*sensor) ? out->wakeup : out->normal).push_back(event);
    }
    stream->flushes.erase(stream->flushes.begin(), stream->flushes.begin() + done);
}

// How long the loop may wait before a flush's time is up; -1 for no limit
int SensorsSubHal::FlushTimeoutLocked() const {
    int64_t now = MonotonicMs();
    int64_t timeout = -1;
    for (const auto& stream : streams_) {
        for (const PendingFlush& flush : stream->flushes) {
            int64_t left = std::max<int64_t>(flush.deadline_ms - now, 0);
            if (timeout < 0 || left < timeout) timeout = left;
        }
    }
    return static_cast<int>(timeout);
}

void SensorsSubHal::HandleEventLocked(Stream* stream, const SscEvent& event, Events* out) {
    if (stream->logged_msg_ids.insert(event.msg_id).second)
        ALOGI("%s: first event %u: %s", stream->info.data_type.c_str(), event.msg_id,
              Hex(event.payload, 48).c_str());

    switch (event.msg_id) {
        case kMsgAttributesEvent:
            return;
        case kMsgFlushEvent:
            CompleteFlushesLocked(stream, true, out);
            return;
        case kMsgErrorEvent:
            ALOGW("%s: error from the sensor core: %s", stream->info.data_type.c_str(),
                  Hex(event.payload, 48).c_str());
            return;
    }
    if (IsConfigEvent(event)) return;

    sample_.Decode(event.payload);

    // A calibration: its bias, { 1 (repeated) bias, ..., 4 accuracy }, or
    // a standard event's values
    if (stream->is_calibration) {
        const std::vector<float>* bias = sample_.Field(1);
        if (bias && bias->size() >= 3) std::copy_n(bias->begin(), 3, stream->bias.begin());
        const std::vector<float>* status = sample_.Field(event.msg_id == kMsgSensorEvent ? 2 : 4);
        stream->bias_status = status && !status->empty() ? static_cast<int>((*status)[0]) : 3;
    }

    for (Sensor* sensor : stream->sensors)
        if (sensor->enabled || sensor->direct_reports) MakeEventLocked(sensor, event, sample_, out);
}

namespace {

// The sensor core reports motion in stock's frame, whose display is the
// panel's native portrait one, which stock's SurfaceFlinger turns by 270
// degrees (LineageOS's ro.surface_flinger.primary_display_orientation).
// Here the panel's native landscape is Android's natural orientation, and
// its frame Android's: x to the right and y up, the camera on top. In the
// sensor core's frame x points up and y left (found rotating the tablet), so
// Android's x is the core's -y and its y the core's x: a quarter turn
// about z.
void ToAndroidFrame(float* x, float* y) {
    float core_x = *x;
    *x = -*y;
    *y = core_x;
}

// A rotation vector's quaternion (x, y, z, w), from the core's device frame
// to Android's: q * (a quarter turn back about z), as Android's coordinates
// are the core's turned a quarter forward
void ToAndroidFrame(float* q) {
    constexpr float k = static_cast<float>(M_SQRT1_2);
    float x = q[0], y = q[1], z = q[2], w = q[3];
    q[0] = k * (x - y);
    q[1] = k * (x + y);
    q[2] = k * (z - w);
    q[3] = k * (w + z);
}

// The quarter turns from the core's natural orientation (y up), to Android's:
// 1 is x up, which is Android's natural one
int ToAndroidOrientation(int turns) {
    return (turns + 3) % 4;
}

}  // namespace

void SensorsSubHal::MakeEventLocked(Sensor* sensor, const SscEvent& event, const SscSample& sample,
                                    Events* out) {
    V2_1::Event e = {};
    e.sensorHandle = sensor->info.sensorHandle;
    e.sensorType = sensor->info.type;
    int64_t now = BoottimeNs();
    e.timestamp = std::min(SscTimestampToBoottimeNs(event.timestamp), now);

    // The values: a standard event's { 1 (repeated) values, 2 accuracy };
    // others' all in order
    const std::vector<float>* field = sample.Field(1);
    const std::vector<float>& values =
            event.msg_id == kMsgSensorEvent && field ? *field : sample.all();
    const std::vector<float>* status_field =
            event.msg_id == kMsgSensorEvent ? sample.Field(2) : nullptr;
    int status = status_field && !status_field->empty() ? static_cast<int>((*status_field)[0]) : 3;
    auto value = [&](size_t i) { return i < values.size() ? values[i] : 0.0f; };

    const Stream* cal = sensor->calibration;
    switch (sensor->mapping->kind) {
        case Kind::kVec3:
            e.u.vec3.x = value(0);
            e.u.vec3.y = value(1);
            e.u.vec3.z = value(2);
            ToAndroidFrame(&e.u.vec3.x, &e.u.vec3.y);
            e.u.vec3.status = ToStatus(status);
            break;
        case Kind::kVec3Second:
            e.u.vec3.x = value(3);
            e.u.vec3.y = value(4);
            e.u.vec3.z = value(5);
            ToAndroidFrame(&e.u.vec3.x, &e.u.vec3.y);
            e.u.vec3.status = ToStatus(status);
            break;
        case Kind::kVec3Calibrated:
            e.u.vec3.x = value(0) - (cal ? cal->bias[0] : 0);
            e.u.vec3.y = value(1) - (cal ? cal->bias[1] : 0);
            e.u.vec3.z = value(2) - (cal ? cal->bias[2] : 0);
            ToAndroidFrame(&e.u.vec3.x, &e.u.vec3.y);
            e.u.vec3.status = ToStatus(cal && cal->bias_status >= 0 ? cal->bias_status : status);
            break;
        case Kind::kVec3Uncalibrated:
            e.u.uncal.x = value(0);
            e.u.uncal.y = value(1);
            e.u.uncal.z = value(2);
            e.u.uncal.x_bias = cal ? cal->bias[0] : 0;
            e.u.uncal.y_bias = cal ? cal->bias[1] : 0;
            e.u.uncal.z_bias = cal ? cal->bias[2] : 0;
            ToAndroidFrame(&e.u.uncal.x, &e.u.uncal.y);
            ToAndroidFrame(&e.u.uncal.x_bias, &e.u.uncal.y_bias);
            break;
        case Kind::kScalar:
            e.u.scalar = value(0);
            break;
        case Kind::kColorTemperature:
            // { the illuminance, the colour temperature, the readings it is
            // from }. Without light there is none.
            if (value(1) <= 0) return;
            e.u.scalar = value(1);
            break;
        case Kind::kProximity:
            // Near (1) at 0 cm, far (0) at the sensor's range
            e.u.scalar = value(0) >= 0.5f ? 0.0f : sensor->info.maxRange;
            break;
        case Kind::kRotation:
            for (size_t i = 0; i < 4; i++) e.u.data[i] = value(i);
            ToAndroidFrame(&e.u.data[0]);
            // The heading's accuracy, in radians: unknown (-1) if not given
            if (sensor->info.type != SensorType::GAME_ROTATION_VECTOR)
                e.u.data[4] = values.size() > 4 ? values[4] : -1.0f;
            break;
        case Kind::kOrientation: {
            // The quarter turns, { 0 to 3, 0 }. Others are kFlat, which keeps
            // the orientation, and what the algorithm says of itself, with a
            // second value.
            float turns = value(0);
            if (values.empty() || value(1) != 0 || turns < 0 || turns > 3) return;
            e.u.scalar = static_cast<float>(ToAndroidOrientation(static_cast<int>(turns)));
            break;
        }
        case Kind::kLift: {
            // As above
            if (values.empty() || value(1) != 0) return;
            const bool was_flat = std::exchange(sensor->was_flat, value(0) == kFlat);
            if (!was_flat || sensor->was_flat) return;
            e.u.scalar = 1.0f;
            break;
        }
        case Kind::kTrigger:
            e.u.scalar = 1.0f;
            break;
        case Kind::kStepCounter:
            // The sensor core counts from the request
            sensor->steps = sensor->steps_base + static_cast<uint64_t>(std::max(0.0f, value(0)));
            e.u.stepCount = sensor->steps;
            break;
        case Kind::kBytes: {
            std::string_view bytes = FirstBytes(event);
            for (size_t i = 0; i < bytes.size() && i < 16; i++)
                e.u.data[i] = static_cast<uint8_t>(bytes[i]);
            break;
        }
        case Kind::kRaw:
            for (size_t i = 0; i < values.size() && i < 16; i++) e.u.data[i] = values[i];
            break;
    }

    if (sensor->direct_reports) WriteDirectLocked(sensor, e);
    if (!sensor->enabled) return;

    // Measured before the sensor was activated: the sensor core can still
    // have events from the last time. Sensors that report changes do report
    // an older state.
    if (IsContinuous(*sensor) && e.timestamp < sensor->activated_ns) return;

    // A gesture's state as it starts isn't one: it would wake the tablet
    // as soon as the screen turned off
    if (IsOneShot(*sensor) && e.timestamp < sensor->activated_ns + kGestureSettleNs) return;

    if (IsOnChange(*sensor)) {
        std::array<float, 16> current;
        for (size_t i = 0; i < current.size(); i++) current[i] = e.u.data[i];
        if (sensor->has_last && current == sensor->last) return;
        sensor->has_last = true;
        sensor->last = current;
    }
    sensor->events++;
    if (IsWakeUp(*sensor))
        out->wakeup.push_back(e);
    else
        out->normal.push_back(e);

    if (IsOneShot(*sensor)) {
        // Fired: a one-shot sensor deactivates itself
        sensor->enabled = false;
        UpdateStreamLocked(sensor->stream);
    }
}

// Writes the event into the channels that report the sensor, no faster than
// their rate levels: a stream others ask more of is thinned out
void SensorsSubHal::WriteDirectLocked(Sensor* sensor, const V2_1::Event& e) {
    for (auto& channel : channels_) {
        auto it = channel->reports.find(sensor->info.sensorHandle);
        if (it == channel->reports.end() || channel->slots == 0) continue;
        DirectChannel::Report& report = it->second;
        int64_t period_ns = static_cast<int64_t>(1e9f / kDirectRates[report.level]);
        if (e.timestamp - report.last_ns < period_ns * 9 / 10) continue;
        report.last_ns = e.timestamp;

        // The event, then its counter, which tells the reader it's there
        auto* slot = static_cast<DirectEvent*>(channel->base) + channel->next;
        channel->next = (channel->next + 1) % channel->slots;
        if (++channel->counter == 0) channel->counter = 1;
        slot->version = sizeof(DirectEvent);
        slot->sensor = sensor->info.sensorHandle;
        slot->type = static_cast<int32_t>(sensor->info.type);
        slot->timestamp = e.timestamp;
        memcpy(slot->data, &e.u, sizeof(slot->data));
        slot->flags = 0;
        __atomic_store_n(&slot->counter, channel->counter, __ATOMIC_RELEASE);
    }
}

void SensorsSubHal::Post(Events* events) {
    sp<IHalProxyCallback> callback;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        callback = callback_;
    }
    if (!callback) return;
    if (!events->normal.empty())
        callback->postEvents(events->normal, callback->createScopedWakelock(false));
    if (!events->wakeup.empty())
        callback->postEvents(events->wakeup, callback->createScopedWakelock(true));
}

}  // namespace gts6lwifi::sensors

::android::hardware::sensors::V2_1::implementation::ISensorsSubHal* sensorsHalGetSubHal_2_1(
        uint32_t* version) {
    static gts6lwifi::sensors::SensorsSubHal subHal;
    *version = SUB_HAL_2_1_VERSION;
    return &subHal;
}
