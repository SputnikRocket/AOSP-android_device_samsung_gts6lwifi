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
 * The touchscreen's single tap with the screen off, for AOSP's sensors
 * multi-HAL. Android has no type for it, but the system interface takes a
 * vendor sensor for its "Tap to check tablet" gesture, whose type the
 * framework's overlay names (config_dozeTapSensorType).
 *
 * The touchscreen's controller watches for the tap in its low power mode, and
 * the kernel reports it as MSC_GESTURE: see the kernel tree's
 * Documentation/ABI/testing/sysfs-driver-input-fts1ba90a.
 */

#define LOG_TAG "sensors-tap"

#include "TapSubHal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <memory>

#include <android-base/file.h>
#include <android-base/properties.h>
#include <log/log.h>

namespace gts6lwifi::sensors {

using ::android::base::GetBoolProperty;
using ::android::base::unique_fd;
using ::android::base::WriteStringToFile;
using ::android::hardware::Void;
using V1_0::Result;
using V1_0::SensorFlagBits;
using V2_1::SensorType;

namespace {

// After those of the sensor core's sub-HAL (sensors/hal) and the grip
// sensors' (sensors/grip); the handle, too, as it says there
constexpr int32_t kHandle = 0x201;
constexpr int32_t kType = static_cast<int32_t>(SensorType::DEVICE_PRIVATE_BASE) + 0x200;

// The value of MSC_GESTURE for a single tap
constexpr int32_t kSingleTap = 1;

// Settings sets it with the gesture's switch. The system interface takes the
// gesture for on until the switch is first used, whatever the overlay has
// (config_dozeTapGestureEnabled), and so asks for the sensor.
constexpr char kSwitchProperty[] = "persist.sys.tap_gesture";

V2_1::SensorInfo MakeInfo() {
    V2_1::SensorInfo info = {};
    info.sensorHandle = kHandle;
    info.name = "FTS1BA90A Tap";
    info.vendor = "STMicroelectronics";
    info.version = 1;
    info.type = static_cast<SensorType>(kType);
    info.typeAsString = "org.gts6lwifi.sensor.tap";
    info.maxRange = 1;
    info.resolution = 1;
    // Next to nothing over what the double tap to wake takes already
    info.power = 0.001f;
    info.minDelay = -1;  // a one-shot sensor's
    info.flags = SensorFlagBits::ONE_SHOT_MODE | SensorFlagBits::WAKE_UP;
    return info;
}

bool HasGestures(int fd) {
    unsigned long codes = 0;
    static_assert(MSC_GESTURE < 8 * sizeof(codes));
    return ioctl(fd, EVIOCGBIT(EV_MSC, sizeof(codes)), &codes) >= 0 &&
           (codes & (1UL << MSC_GESTURE));
}

// Has the kernel leave out all other events: touches would wake the thread,
// for nothing, for as long as the screen is on
bool TakeGesturesOnly(int fd) {
    unsigned long types = 1UL << EV_SYN | 1UL << EV_MSC;
    // For EV_SYN, a mask of the types
    input_mask mask = {
            .type = EV_SYN,
            .codes_size = sizeof(types),
            .codes_ptr = reinterpret_cast<uintptr_t>(&types),
    };
    return ioctl(fd, EVIOCSMASK, &mask) == 0;
}

}  // namespace

TapSubHal::TapSubHal() {
    if (!OpenTouchscreen()) {
        ALOGW("The kernel's touchscreen reports no taps with the screen off");
        return;
    }

    stop_fd_.reset(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
    epoll_fd_.reset(epoll_create1(EPOLL_CLOEXEC));
    epoll_event stop = {.events = EPOLLIN, .data = {.fd = stop_fd_.get()}};
    // From a tap until the loop polls again, by when it has handed the tap on
    // with a wakelock, the tablet can't suspend
    epoll_event input = {.events = EPOLLIN | EPOLLWAKEUP, .data = {.fd = input_fd_.get()}};
    if (epoll_ctl(epoll_fd_.get(), EPOLL_CTL_ADD, stop_fd_.get(), &stop) != 0 ||
        epoll_ctl(epoll_fd_.get(), EPOLL_CTL_ADD, input_fd_.get(), &input) != 0) {
        ALOGE("Can't poll the touchscreen: %s", strerror(errno));
        input_fd_.reset();
        return;
    }
    thread_ = std::thread(&TapSubHal::Loop, this);
}

TapSubHal::~TapSubHal() {
    if (!thread_.joinable()) return;
    uint64_t one = 1;
    (void)!write(stop_fd_.get(), &one, sizeof(one));
    thread_.join();
}

bool TapSubHal::OpenTouchscreen() {
    std::unique_ptr<DIR, decltype(&closedir)> dir(opendir("/dev/input"), closedir);
    if (!dir) {
        ALOGE("Can't list /dev/input: %s", strerror(errno));
        return false;
    }
    while (const dirent* entry = readdir(dir.get())) {
        const std::string name = entry->d_name;
        if (!name.starts_with("event")) continue;
        unique_fd fd(open(("/dev/input/" + name).c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
        if (!fd.ok() || !HasGestures(fd.get())) continue;

        // The clock of a sensor's events: elapsedRealtimeNano()'s
        int clock = CLOCK_BOOTTIME;
        if (ioctl(fd.get(), EVIOCSCLOCKID, &clock) != 0 || !TakeGesturesOnly(fd.get())) {
            ALOGE("Can't set up %s: %s", name.c_str(), strerror(errno));
            return false;
        }
        control_path_ = "/sys/class/input/" + name + "/device/device/single_tap";
        input_fd_ = std::move(fd);
        return true;
    }
    return false;
}

Return<void> TapSubHal::getSensorsList_2_1(V2_1::ISensors::getSensorsList_2_1_cb _hidl_cb) {
    std::vector<V2_1::SensorInfo> list;
    if (input_fd_.ok()) list.push_back(MakeInfo());
    _hidl_cb(list);
    return Void();
}

Return<Result> TapSubHal::setOperationMode(V1_0::OperationMode mode) {
    // No data injection
    return mode == V1_0::OperationMode::NORMAL ? Result::OK : Result::BAD_VALUE;
}

bool TapSubHal::SetWatchedLocked(bool watched) {
    if (WriteStringToFile(watched ? "1" : "0", control_path_)) return true;
    ALOGE("Can't write %s: %s", control_path_.c_str(), strerror(errno));
    return false;
}

Return<Result> TapSubHal::activate(int32_t sensorHandle, bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!input_fd_.ok() || sensorHandle != kHandle) return Result::BAD_VALUE;
    if (enabled == enabled_) return Result::OK;
    if (enabled) {
        const bool watched = GetBoolProperty(kSwitchProperty, false);
        if (watched && !SetWatchedLocked(true)) return Result::INVALID_OPERATION;
    } else {
        SetWatchedLocked(false);
    }
    enabled_ = enabled;
    return Result::OK;
}

Return<Result> TapSubHal::batch(int32_t sensorHandle, int64_t /* samplingPeriodNs */,
                                int64_t /* maxReportLatencyNs */) {
    // No rate, and no FIFO
    return input_fd_.ok() && sensorHandle == kHandle ? Result::OK : Result::BAD_VALUE;
}

Return<Result> TapSubHal::flush(int32_t /* sensorHandle */) {
    // One-shot sensors have nothing to flush
    return Result::BAD_VALUE;
}

Return<Result> TapSubHal::injectSensorData_2_1(const V2_1::Event& event) {
    return event.sensorType == SensorType::ADDITIONAL_INFO ? Result::OK : Result::INVALID_OPERATION;
}

Return<void> TapSubHal::registerDirectChannel(const V1_0::SharedMemInfo& /* mem */,
                                              V2_0::ISensors::registerDirectChannel_cb _hidl_cb) {
    _hidl_cb(Result::INVALID_OPERATION, -1);
    return Void();
}

Return<Result> TapSubHal::unregisterDirectChannel(int32_t /* channelHandle */) {
    return Result::INVALID_OPERATION;
}

Return<void> TapSubHal::configDirectReport(int32_t /* sensorHandle */, int32_t /* channelHandle */,
                                           V1_0::RateLevel /* rate */,
                                           V2_0::ISensors::configDirectReport_cb _hidl_cb) {
    _hidl_cb(Result::INVALID_OPERATION, 0);
    return Void();
}

Return<Result> TapSubHal::initialize(const sp<IHalProxyCallback>& halProxyCallback) {
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = halProxyCallback;
    // The framework (re)started: nothing is active
    if (input_fd_.ok()) SetWatchedLocked(false);
    enabled_ = false;
    return Result::OK;
}

Return<void> TapSubHal::debug(const hidl_handle& fd, const hidl_vec<hidl_string>& /* args */) {
    if (fd.getNativeHandle() == nullptr || fd->numFds < 1) return Void();
    std::lock_guard<std::mutex> lock(mutex_);
    dprintf(fd->data[0], "Tap with the screen off: %s, %s\n",
            input_fd_.ok() ? control_path_.c_str() : "not found",
            enabled_ ? "enabled" : "disabled");
    return Void();
}

void TapSubHal::HandleTaps() {
    std::vector<V2_1::Event> events;
    sp<IHalProxyCallback> callback;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        input_event input;
        while (TEMP_FAILURE_RETRY(read(input_fd_.get(), &input, sizeof(input))) == sizeof(input)) {
            if (input.type != EV_MSC || input.code != MSC_GESTURE || input.value != kSingleTap ||
                !enabled_)
                continue;
            V2_1::Event event = {};
            event.sensorHandle = kHandle;
            event.sensorType = static_cast<SensorType>(kType);
            event.timestamp =
                    input.input_event_sec * 1000000000LL + input.input_event_usec * 1000LL;
            // Where the tap was isn't told: -1, for the system interface
            event.u.data[0] = -1;
            event.u.data[1] = -1;
            events.push_back(event);
            // A one-shot sensor turns itself off
            SetWatchedLocked(false);
            enabled_ = false;
        }
        callback = callback_;
    }
    if (callback && !events.empty())
        callback->postEvents(events, callback->createScopedWakelock(true));
}

void TapSubHal::Loop() {
    for (;;) {
        epoll_event event;
        const int count = TEMP_FAILURE_RETRY(epoll_wait(epoll_fd_.get(), &event, 1, -1));
        if (count < 0) {
            ALOGE("epoll_wait: %s", strerror(errno));
            return;
        }
        if (count == 0) continue;
        if (event.data.fd == stop_fd_.get()) return;
        if (event.events & (EPOLLERR | EPOLLHUP)) {
            ALOGE("The touchscreen is gone");
            return;
        }
        HandleTaps();
    }
}

}  // namespace gts6lwifi::sensors

::android::hardware::sensors::V2_1::implementation::ISensorsSubHal* sensorsHalGetSubHal_2_1(
        uint32_t* version) {
    static gts6lwifi::sensors::TapSubHal subHal;
    *version = SUB_HAL_2_1_VERSION;
    return &subHal;
}
