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
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <V2_1/SubHal.h>

#include "Ssc.h"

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

// How an Android sensor's events are made from its sensor core sensor's
enum class Kind {
    kVec3,              // x, y, z, and their accuracy
    kVec3Calibrated,    // x, y, z less its calibration's bias
    kVec3Uncalibrated,  // x, y, z, and its calibration's bias
    kScalar,            // one value
    kProximity,         // near or far
    kRotation,          // a quaternion, and the heading's accuracy
    kTrigger,           // each event is one occurrence
    kStepCounter,       // the steps since boot, while it was active
    kRaw,               // a vendor sensor: the values as they are
};

struct Mapping;
struct Sensor;

// A sensor of the sensor core, and its stream (a QMI client of its own)
struct Stream {
    SscSensorInfo info;
    // The Android sensors made from its events, in handle order, and
    // whether it is another's calibration
    std::vector<Sensor*> sensors;
    bool is_calibration = false;
    std::unique_ptr<SscClient> client;
    bool active = false;
    float rate = 0;
    // Its requests the sensor core refused since its last event
    int refusals = 0;
    // A calibration's latest bias and accuracy
    std::array<float, 3> bias = {};
    int bias_status = -1;
    std::set<uint32_t> logged_msg_ids;
};

// An Android sensor
struct Sensor {
    V2_1::SensorInfo info;
    const Mapping* mapping = nullptr;
    Stream* stream = nullptr;
    Stream* calibration = nullptr;
    bool enabled = false;
    float rate = 0;
    float min_rate = 0;
    float max_rate = 0;
    // The last event posted, for sensors that report changes only
    bool has_last = false;
    std::array<float, 16> last = {};
    // The step counter's steps before this activation, and in total
    uint64_t steps_base = 0;
    uint64_t steps = 0;
    uint64_t events = 0;
};

class SensorsSubHal : public V2_1::implementation::ISensorsSubHal {
  public:
    SensorsSubHal();
    ~SensorsSubHal();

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

    const std::string getName() override { return "gts6lwifi-ssc"; }
    Return<V1_0::Result> initialize(const sp<IHalProxyCallback>& halProxyCallback) override;

  private:
    struct Events {
        std::vector<V2_1::Event> normal;
        std::vector<V2_1::Event> wakeup;
    };

    void Discover();
    void BuildSensors(const std::vector<SscSensorInfo>& found);
    Sensor* FindSensor(int32_t handle);
    void UpdateStreamLocked(Stream* stream);
    void HandleRefusalLocked(Stream* stream);
    void Rediscover();
    void Loop();
    void Wake();
    void HandleEventLocked(Stream* stream, const SscEvent& event, Events* out);
    void MakeEventLocked(Sensor* sensor, const SscEvent& event, const SscSample& sample,
                         Events* out);
    void Post(Events* events);

    std::mutex mutex_;
    sp<IHalProxyCallback> callback_;
    SscServiceWatcher watcher_;
    SscService service_;
    bool service_up_ = false;
    // After the sensor core's service came back, or refused to stream: its
    // sensors, to look up again before streaming, until this time
    // (MonotonicMs)
    bool rediscover_ = false;
    int64_t rediscover_until_ = 0;
    std::vector<std::unique_ptr<Stream>> streams_;
    std::vector<std::unique_ptr<Sensor>> sensors_;
    SscSample sample_;  // each event's, on the loop's thread
    int wake_fd_ = -1;
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace gts6lwifi::sensors
