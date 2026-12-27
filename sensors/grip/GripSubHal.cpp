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
 * The grip sensors, for AOSP's sensors multi-HAL: a sub-HAL that reads the
 * kernel's two (GripSensor.h). Android has no type for them: each is a vendor
 * sensor that apps can find by name, and reports, on a change, a value for
 * each of its two electrodes: 1 with something close, 0 without.
 *
 * It also has them calibrate themselves when the cover closes, as stock's
 * driver does: the cover's own effect isn't a grip.
 */

#define LOG_TAG "sensors-grip"

#include "GripSubHal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <memory>

#include <log/log.h>
#include <utils/SystemClock.h>

namespace gts6lwifi::sensors {

using ::android::base::unique_fd;
using ::android::hardware::Void;
using V1_0::MetaDataEventType;
using V1_0::Result;
using V1_0::SensorFlagBits;
using V2_1::SensorType;

namespace {

// Vendor types, after those of the sensor core's sub-HAL (sensors/hal)
constexpr int32_t kTypeBase = static_cast<int32_t>(SensorType::DEVICE_PRIVATE_BASE) + 0x100;
constexpr char kWifiLabel[] = "proximity-wifi";

// The multi-HAL gives every sensor's direct report requests, without the
// sub-HAL's index in the handle, to the one sub-HAL with direct channels
// (sensors/hal). These handles are none of its, so that it refuses them.
constexpr int32_t kFirstHandle = 0x101;

V2_1::SensorInfo MakeInfo(int32_t handle, const std::string& label) {
    const bool wifi = label == kWifiLabel;
    V2_1::SensorInfo info = {};
    info.sensorHandle = handle;
    info.name = wifi ? "A96T356 Grip (Wi-Fi antennas)" : "A96T356 Grip";
    info.vendor = "ABOV";
    info.version = 1;
    info.type = static_cast<SensorType>(kTypeBase + (wifi ? 1 : 0));
    info.typeAsString = wifi ? "com.abov.sensor.grip_wifi" : "com.abov.sensor.grip";
    info.maxRange = 1;
    info.resolution = 1;
    info.power = 0.75f;  // mA, as in stock's sensors.grip.so
    info.flags = static_cast<uint32_t>(SensorFlagBits::ON_CHANGE_MODE);
    return info;
}

// The input device with the cover's switch
unique_fd OpenLid() {
    std::unique_ptr<DIR, decltype(&closedir)> dir(opendir("/dev/input"), closedir);
    if (!dir) {
        ALOGE("Can't list /dev/input: %s", strerror(errno));
        return {};
    }
    while (const dirent* entry = readdir(dir.get())) {
        if (strncmp(entry->d_name, "event", 5) != 0) continue;
        const std::string path = std::string("/dev/input/") + entry->d_name;
        unique_fd fd(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
        unsigned long switches = 0;
        static_assert(SW_LID < 8 * sizeof(switches));
        if (fd.ok() && ioctl(fd.get(), EVIOCGBIT(EV_SW, sizeof(switches)), &switches) >= 0 &&
            (switches & (1UL << SW_LID)))
            return fd;
    }
    ALOGW("No input device with the cover's switch");
    return {};
}

}  // namespace

GripSubHal::GripSubHal() {
    for (GripSensor& grip : GripSensor::FindAll()) {
        const int32_t handle = kFirstHandle + static_cast<int32_t>(sensors_.size());
        V2_1::SensorInfo info = MakeInfo(handle, grip.label());
        sensors_.push_back({std::move(info), std::move(grip)});
    }
    if (sensors_.empty()) {
        ALOGE("The kernel has no grip sensors");
        return;
    }
    lid_fd_ = OpenLid();
    wake_fd_.reset(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
    thread_ = std::thread(&GripSubHal::Loop, this);
}

GripSubHal::~GripSubHal() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    if (thread_.joinable()) {
        Wake();
        thread_.join();
    }
}

GripSubHal::Sensor* GripSubHal::FindSensor(int32_t handle) {
    if (handle < kFirstHandle) return nullptr;
    const size_t index = static_cast<size_t>(handle - kFirstHandle);
    return index < sensors_.size() ? &sensors_[index] : nullptr;
}

Return<void> GripSubHal::getSensorsList_2_1(V2_1::ISensors::getSensorsList_2_1_cb _hidl_cb) {
    std::vector<V2_1::SensorInfo> list;
    for (const Sensor& sensor : sensors_) list.push_back(sensor.info);
    _hidl_cb(list);
    return Void();
}

Return<Result> GripSubHal::setOperationMode(V1_0::OperationMode mode) {
    // No data injection
    return mode == V1_0::OperationMode::NORMAL ? Result::OK : Result::BAD_VALUE;
}

Return<Result> GripSubHal::activate(int32_t sensorHandle, bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    Sensor* sensor = FindSensor(sensorHandle);
    if (!sensor) return Result::BAD_VALUE;
    if (sensor->enabled == enabled) return Result::OK;
    if (!sensor->grip.SetEnabled(enabled) && enabled) return Result::INVALID_OPERATION;
    sensor->enabled = enabled;
    // A sensor that reports changes reports its state when activated
    if (enabled) {
        QueueStateLocked(*sensor);
        Wake();
    }
    return Result::OK;
}

Return<Result> GripSubHal::batch(int32_t sensorHandle, int64_t /* samplingPeriodNs */,
                                 int64_t /* maxReportLatencyNs */) {
    // The sensors have no rate, and no FIFO
    return FindSensor(sensorHandle) ? Result::OK : Result::BAD_VALUE;
}

Return<Result> GripSubHal::flush(int32_t sensorHandle) {
    std::lock_guard<std::mutex> lock(mutex_);
    const Sensor* sensor = FindSensor(sensorHandle);
    if (!sensor || !sensor->enabled) return Result::BAD_VALUE;
    V2_1::Event event = {};
    event.sensorHandle = sensorHandle;
    event.sensorType = SensorType::META_DATA;
    event.u.meta.what = MetaDataEventType::META_DATA_FLUSH_COMPLETE;
    pending_.push_back(event);
    Wake();
    return Result::OK;
}

Return<Result> GripSubHal::injectSensorData_2_1(const V2_1::Event& event) {
    return event.sensorType == SensorType::ADDITIONAL_INFO ? Result::OK : Result::INVALID_OPERATION;
}

Return<void> GripSubHal::registerDirectChannel(const V1_0::SharedMemInfo& /* mem */,
                                               V2_0::ISensors::registerDirectChannel_cb _hidl_cb) {
    _hidl_cb(Result::INVALID_OPERATION, -1);
    return Void();
}

Return<Result> GripSubHal::unregisterDirectChannel(int32_t /* channelHandle */) {
    return Result::INVALID_OPERATION;
}

Return<void> GripSubHal::configDirectReport(int32_t /* sensorHandle */, int32_t /* channelHandle */,
                                            V1_0::RateLevel /* rate */,
                                            V2_0::ISensors::configDirectReport_cb _hidl_cb) {
    _hidl_cb(Result::INVALID_OPERATION, 0);
    return Void();
}

Return<Result> GripSubHal::initialize(const sp<IHalProxyCallback>& halProxyCallback) {
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = halProxyCallback;
    // The framework (re)started: nothing is active
    pending_.clear();
    for (Sensor& sensor : sensors_) {
        if (sensor.enabled) sensor.grip.SetEnabled(false);
        sensor.enabled = false;
    }
    return Result::OK;
}

Return<void> GripSubHal::debug(const hidl_handle& fd, const hidl_vec<hidl_string>& /* args */) {
    if (fd.getNativeHandle() == nullptr || fd->numFds < 1) return Void();
    std::lock_guard<std::mutex> lock(mutex_);
    for (const Sensor& sensor : sensors_)
        dprintf(fd->data[0], "%d %s (%s): %s, last %d %d\n", sensor.info.sensorHandle,
                sensor.info.name.c_str(), sensor.grip.label().c_str(),
                sensor.enabled ? "enabled" : "disabled", sensor.grip.near()[0],
                sensor.grip.near()[1]);
    dprintf(fd->data[0], "Cover's switch: %s\n", lid_fd_.ok() ? "found" : "not found");
    return Void();
}

void GripSubHal::Wake() {
    uint64_t one = 1;
    (void)!write(wake_fd_.get(), &one, sizeof(one));
}

void GripSubHal::QueueStateLocked(const Sensor& sensor) {
    V2_1::Event event = {};
    event.sensorHandle = sensor.info.sensorHandle;
    event.sensorType = sensor.info.type;
    event.timestamp = ::android::elapsedRealtimeNano();
    for (size_t i = 0; i < GripSensor::kChannels; i++)
        event.u.data[i] = sensor.grip.near()[i] ? 1.0f : 0.0f;
    pending_.push_back(event);
}

void GripSubHal::HandleLidLocked() {
    bool closed = false;
    input_event event;
    ssize_t size;
    while ((size = TEMP_FAILURE_RETRY(read(lid_fd_.get(), &event, sizeof(event)))) == sizeof(event))
        if (event.type == EV_SW && event.code == SW_LID) closed = event.value != 0;
    if (size == 0 || (size < 0 && errno != EAGAIN)) {
        ALOGE("The cover's switch is gone: %s", strerror(errno));
        lid_fd_.reset();
    }
    if (!closed) return;
    for (Sensor& sensor : sensors_) sensor.grip.Calibrate();
}

void GripSubHal::Loop() {
    for (;;) {
        // poll() leaves out a descriptor of -1: the cover's switch, if there
        // is none
        std::vector<pollfd> fds = {{wake_fd_.get(), POLLIN, 0}, {lid_fd_.get(), POLLIN, 0}};
        for (const Sensor& sensor : sensors_) fds.push_back({sensor.grip.event_fd(), POLLIN, 0});
        if (poll(fds.data(), fds.size(), -1) < 0) {
            if (errno == EINTR) continue;
            ALOGE("poll: %s", strerror(errno));
            return;
        }
        if (fds[0].revents) {
            uint64_t count;
            (void)!read(wake_fd_.get(), &count, sizeof(count));
        }

        std::vector<V2_1::Event> events;
        sp<IHalProxyCallback> callback;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            if (fds[1].revents) HandleLidLocked();
            for (size_t i = 0; i < sensors_.size(); i++) {
                Sensor& sensor = sensors_[i];
                if (fds[i + 2].revents && sensor.grip.ReadEvents() && sensor.enabled)
                    QueueStateLocked(sensor);
            }
            events.swap(pending_);
            callback = callback_;
        }
        if (callback && !events.empty())
            callback->postEvents(events, callback->createScopedWakelock(false));
    }
}

}  // namespace gts6lwifi::sensors

::android::hardware::sensors::V2_1::implementation::ISensorsSubHal* sensorsHalGetSubHal_2_1(
        uint32_t* version) {
    static gts6lwifi::sensors::GripSubHal subHal;
    *version = SUB_HAL_2_1_VERSION;
    return &subHal;
}
