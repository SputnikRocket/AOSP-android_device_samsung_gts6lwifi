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

#include <array>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <V2_1/SubHal.h>
#include <aidl/vendor/gts6lwifi/spen/BnSPen.h>
#include <android-base/unique_fd.h>

#include "SPen.h"

namespace gts6lwifi::sensors {

namespace V1_0 = ::android::hardware::sensors::V1_0;
namespace V2_0 = ::android::hardware::sensors::V2_0;
namespace V2_1 = ::android::hardware::sensors::V2_1;
using ::android::sp;
using ::android::hardware::hidl_handle;
using ::android::hardware::hidl_string;
using ::android::hardware::hidl_vec;
using ::android::hardware::Return;
using V2_1::implementation::IHalProxyCallback;

class SPenSubHal : public V2_1::implementation::ISensorsSubHal {
  public:
    SPenSubHal();
    ~SPenSubHal();

    Return<void> getSensorsList_2_1(V2_1::ISensors::getSensorsList_2_1_cb _hidl_cb) override;
    Return<V1_0::Result> setOperationMode(V1_0::OperationMode mode) override;
    Return<V1_0::Result> activate(int32_t sensorHandle, bool enabled) override;
    Return<V1_0::Result> batch(int32_t sensorHandle, int64_t samplingPeriodNs,
                               int64_t maxReportLatencyNs) override;
    Return<V1_0::Result> flush(int32_t sensorHandle) override;
    Return<V1_0::Result> injectSensorData_2_1(const V2_1::Event& event) override;
    Return<void> registerDirectChannel(const V1_0::SharedMemInfo& mem,
                                       V2_0::ISensors::registerDirectChannel_cb _hidl_cb) override;
    Return<V1_0::Result> unregisterDirectChannel(int32_t channelHandle) override;
    Return<void> configDirectReport(int32_t sensorHandle, int32_t channelHandle,
                                    V1_0::RateLevel rate,
                                    V2_0::ISensors::configDirectReport_cb _hidl_cb) override;
    Return<void> debug(const hidl_handle& fd, const hidl_vec<hidl_string>& args) override;

    const std::string getName() override { return "gts6lwifi-spen"; }
    Return<V1_0::Result> initialize(const sp<IHalProxyCallback>& halProxyCallback) override;

    // For the service
    bool IsNearScreen();
    // What the pen said over Bluetooth
    void SetConnected(bool connected);
    void SetBatteryLevel(int level);
    void SetButton(bool pressed);
    void ReportMotion(int right, int up);

  private:
    // The sensors, in the order of their handles
    enum Index : size_t { kDetector, kBattery, kButton, kMotion, kSensors };

    void QueueLocked(Index index, float value0, float value1);
    void QueueStateLocked(Index index);
    void UpdateCharging();
    void Loop();
    void Wake();

    std::mutex mutex_;
    sp<IHalProxyCallback> callback_;
    std::vector<V2_1::SensorInfo> infos_;  // empty without the digitizer
    std::array<bool, kSensors> enabled_ = {};
    std::vector<V2_1::Event> pending_;  // for the loop to post
    SPen spen_;
    int level_;
    bool charging_ = false;
    bool update_charging_ = true;
    bool pressed_ = false;
    ::android::base::unique_fd wake_fd_;
    bool stopping_ = false;
    std::thread thread_;
    std::shared_ptr<::aidl::vendor::gts6lwifi::spen::BnSPen> service_;
};

}  // namespace gts6lwifi::sensors
