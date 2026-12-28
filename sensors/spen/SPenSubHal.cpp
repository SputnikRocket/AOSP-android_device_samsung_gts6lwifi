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
 * The S Pen, for AOSP's sensors multi-HAL. Its position, pressure and tilt on
 * the screen are input, and go to the app that is written in. This sub-HAL
 * has what isn't, as vendor sensors that apps can find by name:
 *
 *  - whether the pen is on the tablet's back (1 or 0)
 *  - its battery: the level in percent (-1 while unknown), and whether the
 *    tablet charges it (1 or 0)
 *  - its button, pressed or not, also away from the screen (1 or 0)
 *  - how it moves in the air while its button is held, to the right and up
 *
 * The kernel's digitizer says the first, and whether the pen is charged
 * (SPen.h). The rest comes over Bluetooth, from the S Pen's app (spen/),
 * which holds the connection: it calls the service that is here as well.
 */

#define LOG_TAG "sensors-spen"

#include "SPenSubHal.h"

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <limits>

#include <android/binder_manager.h>
#include <log/log.h>
#include <utils/SystemClock.h>

namespace gts6lwifi::sensors {

using ::aidl::vendor::gts6lwifi::spen::BnSPen;
using ::android::hardware::Void;
using ::ndk::ScopedAStatus;
using V1_0::MetaDataEventType;
using V1_0::Result;
using V1_0::SensorFlagBits;
using V2_1::SensorType;

namespace {

// Vendor types, after those of the grip sensors' sub-HAL (sensors/grip)
constexpr int32_t kTypeBase = static_cast<int32_t>(SensorType::DEVICE_PRIVATE_BASE) + 0x200;

// None of the handles of the sensor core's sub-HAL, as the grip sensors' aren't
constexpr int32_t kFirstHandle = 0x201;

constexpr int kUnknownLevel = -1;

V2_1::SensorInfo MakeInfo(size_t index, const char* name, const char* type, float max_range,
                          SensorFlagBits mode) {
    V2_1::SensorInfo info = {};
    info.sensorHandle = kFirstHandle + static_cast<int32_t>(index);
    info.name = name;
    info.vendor = "Samsung";
    info.version = 1;
    info.type = static_cast<SensorType>(kTypeBase + static_cast<int32_t>(index));
    info.typeAsString = type;
    info.maxRange = max_range;
    info.resolution = 1;
    info.power = 0.001f;  // mA: they add nothing to what the pen takes anyway
    info.flags = static_cast<uint32_t>(mode);
    return info;
}

ScopedAStatus ToStatus(int error) {
    return error ? ScopedAStatus::fromServiceSpecificErrorWithMessage(error, strerror(error))
                 : ScopedAStatus::ok();
}

class SPenService : public BnSPen {
  public:
    explicit SPenService(SPenSubHal* sub_hal) : sub_hal_(sub_hal) {}

    ScopedAStatus isCharging(bool* _aidl_return) override {
        return ToStatus(SPen::GetCharging(_aidl_return));
    }
    ScopedAStatus setChargingAllowed(bool allowed) override {
        return ToStatus(SPen::SetChargingAllowed(allowed));
    }
    ScopedAStatus setWakeupAllowed(bool allowed) override {
        return ToStatus(SPen::SetWakeupAllowed(allowed));
    }
    ScopedAStatus isNearScreen(bool* _aidl_return) override {
        *_aidl_return = sub_hal_->IsNearScreen();
        return ScopedAStatus::ok();
    }
    ScopedAStatus onConnectionChanged(bool connected) override {
        sub_hal_->SetConnected(connected);
        return ScopedAStatus::ok();
    }
    ScopedAStatus onBatteryLevelChanged(int32_t level) override {
        if (level < 0 || level > 100) return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        sub_hal_->SetBatteryLevel(level);
        return ScopedAStatus::ok();
    }
    ScopedAStatus onButtonChanged(bool pressed) override {
        sub_hal_->SetButton(pressed);
        return ScopedAStatus::ok();
    }
    ScopedAStatus onMotion(int32_t right, int32_t up) override {
        sub_hal_->ReportMotion(right, up);
        return ScopedAStatus::ok();
    }

  private:
    SPenSubHal* const sub_hal_;  // there as long as the process
};

}  // namespace

SPenSubHal::SPenSubHal() : level_(kUnknownLevel) {
    service_ = ::ndk::SharedRefBase::make<SPenService>(this);
    const std::string name = std::string(BnSPen::descriptor) + "/default";
    const binder_status_t status =
            AServiceManager_addService(service_->asBinder().get(), name.c_str());
    if (status != STATUS_OK) ALOGE("Can't register %s: %d", name.c_str(), status);

    if (!spen_.ok()) {
        ALOGE("The kernel has no S Pen");
        return;
    }
    infos_ = {
            MakeInfo(kDetector, "S Pen Detector", "com.samsung.sensor.spen_detector", 1,
                     SensorFlagBits::ON_CHANGE_MODE),
            MakeInfo(kBattery, "S Pen Battery", "com.samsung.sensor.spen_battery", 100,
                     SensorFlagBits::ON_CHANGE_MODE),
            MakeInfo(kButton, "S Pen Button", "com.samsung.sensor.spen_button", 1,
                     SensorFlagBits::ON_CHANGE_MODE),
            MakeInfo(kMotion, "S Pen Air Motion", "com.samsung.sensor.spen_motion",
                     std::numeric_limits<int16_t>::max(), SensorFlagBits::SPECIAL_REPORTING_MODE),
    };
    wake_fd_.reset(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
    thread_ = std::thread(&SPenSubHal::Loop, this);
}

SPenSubHal::~SPenSubHal() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    if (thread_.joinable()) {
        Wake();
        thread_.join();
    }
}

Return<void> SPenSubHal::getSensorsList_2_1(V2_1::ISensors::getSensorsList_2_1_cb _hidl_cb) {
    _hidl_cb(infos_);
    return Void();
}

Return<Result> SPenSubHal::setOperationMode(V1_0::OperationMode mode) {
    // No data injection
    return mode == V1_0::OperationMode::NORMAL ? Result::OK : Result::BAD_VALUE;
}

Return<Result> SPenSubHal::activate(int32_t sensorHandle, bool enabled) {
    const size_t index = static_cast<size_t>(sensorHandle - kFirstHandle);
    if (index >= infos_.size()) return Result::BAD_VALUE;
    std::lock_guard<std::mutex> lock(mutex_);
    if (enabled_[index] == enabled) return Result::OK;
    enabled_[index] = enabled;
    // A sensor that reports changes reports its state when activated
    if (enabled) {
        QueueStateLocked(static_cast<Index>(index));
        Wake();
    }
    return Result::OK;
}

Return<Result> SPenSubHal::batch(int32_t sensorHandle, int64_t /* samplingPeriodNs */,
                                 int64_t /* maxReportLatencyNs */) {
    // The sensors have no rate, and no FIFO
    const size_t index = static_cast<size_t>(sensorHandle - kFirstHandle);
    return index < infos_.size() ? Result::OK : Result::BAD_VALUE;
}

Return<Result> SPenSubHal::flush(int32_t sensorHandle) {
    const size_t index = static_cast<size_t>(sensorHandle - kFirstHandle);
    std::lock_guard<std::mutex> lock(mutex_);
    if (index >= infos_.size() || !enabled_[index]) return Result::BAD_VALUE;
    V2_1::Event event = {};
    event.sensorHandle = sensorHandle;
    event.sensorType = SensorType::META_DATA;
    event.u.meta.what = MetaDataEventType::META_DATA_FLUSH_COMPLETE;
    pending_.push_back(event);
    Wake();
    return Result::OK;
}

Return<Result> SPenSubHal::injectSensorData_2_1(const V2_1::Event& event) {
    return event.sensorType == SensorType::ADDITIONAL_INFO ? Result::OK : Result::INVALID_OPERATION;
}

Return<void> SPenSubHal::registerDirectChannel(const V1_0::SharedMemInfo& /* mem */,
                                               V2_0::ISensors::registerDirectChannel_cb _hidl_cb) {
    _hidl_cb(Result::INVALID_OPERATION, -1);
    return Void();
}

Return<Result> SPenSubHal::unregisterDirectChannel(int32_t /* channelHandle */) {
    return Result::INVALID_OPERATION;
}

Return<void> SPenSubHal::configDirectReport(int32_t /* sensorHandle */, int32_t /* channelHandle */,
                                            V1_0::RateLevel /* rate */,
                                            V2_0::ISensors::configDirectReport_cb _hidl_cb) {
    _hidl_cb(Result::INVALID_OPERATION, 0);
    return Void();
}

Return<Result> SPenSubHal::initialize(const sp<IHalProxyCallback>& halProxyCallback) {
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = halProxyCallback;
    // The framework (re)started: nothing is active, and nobody holds the
    // connection to the pen
    pending_.clear();
    enabled_ = {};
    level_ = kUnknownLevel;
    pressed_ = false;
    return Result::OK;
}

Return<void> SPenSubHal::debug(const hidl_handle& fd, const hidl_vec<hidl_string>& /* args */) {
    if (fd.getNativeHandle() == nullptr || fd->numFds < 1) return Void();
    std::lock_guard<std::mutex> lock(mutex_);
    dprintf(fd->data[0], "S Pen: %s, %s, battery %d%%, button %s\n",
            spen_.attached() ? "on the back" : "off the back",
            charging_ ? "charging" : "not charging", level_, pressed_ ? "pressed" : "released");
    for (const V2_1::SensorInfo& info : infos_)
        dprintf(fd->data[0], "%d %s: %s\n", info.sensorHandle, info.name.c_str(),
                enabled_[info.sensorHandle - kFirstHandle] ? "enabled" : "disabled");
    return Void();
}

bool SPenSubHal::IsNearScreen() {
    std::lock_guard<std::mutex> lock(mutex_);
    return spen_.IsNearScreen();
}

void SPenSubHal::SetConnected(bool connected) {
    if (connected) return;
    std::lock_guard<std::mutex> lock(mutex_);
    // Nothing more is known of the pen, and it can't say that its button was
    // released
    if (level_ != kUnknownLevel) {
        level_ = kUnknownLevel;
        QueueStateLocked(kBattery);
    }
    if (pressed_) {
        pressed_ = false;
        QueueStateLocked(kButton);
    }
    Wake();
}

void SPenSubHal::SetBatteryLevel(int level) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (level_ == level) return;
    level_ = level;
    QueueStateLocked(kBattery);
    // The pen may be full
    update_charging_ = true;
    Wake();
}

void SPenSubHal::SetButton(bool pressed) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (pressed_ == pressed) return;
    pressed_ = pressed;
    QueueStateLocked(kButton);
    Wake();
}

void SPenSubHal::ReportMotion(int right, int up) {
    std::lock_guard<std::mutex> lock(mutex_);
    QueueLocked(kMotion, right, up);
    Wake();
}

void SPenSubHal::Wake() {
    uint64_t one = 1;
    (void)!write(wake_fd_.get(), &one, sizeof(one));
}

void SPenSubHal::QueueLocked(Index index, float value0, float value1) {
    if (!enabled_[index]) return;
    V2_1::Event event = {};
    event.sensorHandle = infos_[index].sensorHandle;
    event.sensorType = infos_[index].type;
    event.timestamp = ::android::elapsedRealtimeNano();
    event.u.data[0] = value0;
    event.u.data[1] = value1;
    pending_.push_back(event);
}

void SPenSubHal::QueueStateLocked(Index index) {
    switch (index) {
        case kDetector:
            return QueueLocked(index, spen_.attached(), 0);
        case kBattery:
            return QueueLocked(index, level_, charging_);
        case kButton:
            return QueueLocked(index, pressed_, 0);
        default:
            // Only reports what happens
            return;
    }
}

// Not under the lock: the digitizer may take a while to answer
void SPenSubHal::UpdateCharging() {
    bool charging = false;
    if (SPen::GetCharging(&charging)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (charging_ == charging) return;
    charging_ = charging;
    QueueStateLocked(kBattery);
}

void SPenSubHal::Loop() {
    for (;;) {
        bool update_charging;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            update_charging = update_charging_;
            update_charging_ = false;
        }
        if (update_charging) UpdateCharging();

        std::vector<V2_1::Event> events;
        sp<IHalProxyCallback> callback;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            events.swap(pending_);
            callback = callback_;
        }
        if (callback && !events.empty())
            callback->postEvents(events, callback->createScopedWakelock(false));

        // poll() leaves out a descriptor of -1: the switch, if it is gone
        pollfd fds[] = {{wake_fd_.get(), POLLIN, 0}, {spen_.event_fd(), POLLIN, 0}};
        while (poll(fds, std::size(fds), -1) < 0) {
            if (errno == EINTR) continue;
            ALOGE("poll: %s", strerror(errno));
            return;
        }
        if (fds[0].revents) {
            uint64_t count;
            (void)!read(wake_fd_.get(), &count, sizeof(count));
        }
        if (fds[1].revents) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (spen_.ReadEvents()) {
                QueueStateLocked(kDetector);
                update_charging_ = true;
            }
        }
    }
}

}  // namespace gts6lwifi::sensors

::android::hardware::sensors::V2_1::implementation::ISensorsSubHal* sensorsHalGetSubHal_2_1(
        uint32_t* version) {
    static gts6lwifi::sensors::SPenSubHal subHal;
    *version = SUB_HAL_2_1_VERSION;
    return &subHal;
}
