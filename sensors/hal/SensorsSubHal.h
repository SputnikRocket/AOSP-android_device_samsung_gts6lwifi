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
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <V2_1/SubHal.h>
#include <android-base/unique_fd.h>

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
    kVec3Second,        // x, y, z, after three other values, and their accuracy
    kVec3Calibrated,    // x, y, z less its calibration's bias
    kVec3Uncalibrated,  // x, y, z, and its calibration's bias
    kScalar,            // one value
    kColorTemperature,  // the light's, in kelvins, after another value
    kProximity,         // near or far
    kRotation,          // a quaternion, and the heading's accuracy
    kOrientation,       // the quarter turns from the natural orientation
    kLift,              // the same value: once the device, which lay flat, is held up
    kTrigger,           // each event is one occurrence
    kStepCounter,       // the steps since boot, while it was active
    kBytes,             // a vendor sensor: the event's bytes as values
    kRaw,               // a vendor sensor: the values as they are
};

struct Mapping;
struct Sensor;

// A flush asked for: completed once the sensor core's flush event comes,
// or at the deadline (MonotonicMs; 0: as soon as the loop gets to it)
struct PendingFlush {
    int32_t handle = 0;
    int64_t deadline_ms = 0;
};

// A sensor of the sensor core, and its stream (a QMI client of its own)
struct Stream {
    SscSensorInfo info;
    // The Android sensors made from its events, in handle order, and
    // whether it is another's calibration
    std::vector<Sensor*> sensors;
    bool is_calibration = false;
    // One of stock's algorithms: the rate it runs at, else 0
    float algorithm_rate = 0;
    // The persistent motion detector: what it is asked to detect, else -1
    int detection = -1;
    std::unique_ptr<SscClient> client;
    bool active = false;
    // One of its enabled sensors is a wake-up one
    bool wakeup = false;
    float rate = 0;
    uint32_t batch_us = 0;
    // The sensor core refused its request with a batch period: none since,
    // until the SLPI restarts
    bool no_batching = false;
    std::vector<PendingFlush> flushes;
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
    int64_t activated_ns = 0;
    float rate = 0;
    float min_rate = 0;
    float max_rate = 0;
    int64_t latency_ns = 0;  // the most its events may be held, batched
    // Direct report: its highest rate level (0: none), and the channels
    // reporting it
    int direct_level_max = 0;
    int direct_reports = 0;
    // The last event posted, for sensors that report changes only
    bool has_last = false;
    std::array<float, 16> last = {};
    // The lift gesture: the device was last lying flat
    bool was_flat = false;
    // The step counter's steps before its stream's request, and in total
    uint64_t steps_base = 0;
    uint64_t steps = 0;
    uint64_t events = 0;
};

// A direct channel: shared memory the HAL writes sensors' events into, as
// sensors_event_t, for apps that read them themselves
struct DirectChannel {
    struct Report {
        int level = 0;
        int64_t last_ns = 0;  // the last event written's time, at first the report's start
    };

    ~DirectChannel();

    int32_t handle = 0;
    void* base = nullptr;
    size_t size = 0;
    size_t slots = 0;  // the events it holds
    size_t next = 0;   // the slot written next
    uint32_t counter = 0;
    std::map<int32_t, Report> reports;  // by sensor handle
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
    SscDelivery Delivery(const Stream& stream) const;
    bool PollStreamLocked(Stream* stream, int op);
    void HandleRefusalLocked(Stream* stream);
    void Rediscover();
    void HandleServiceLocked();
    void ReceiveLocked(Stream* stream, Events* out);
    void Loop();
    void Wake();
    void HandleEventLocked(Stream* stream, const SscEvent& event, Events* out);
    void MakeEventLocked(Sensor* sensor, const SscEvent& event, const SscSample& sample,
                         Events* out);
    void CompleteFlushesLocked(Stream* stream, bool flushed, Events* out);
    int FlushTimeoutLocked() const;
    DirectChannel* FindChannel(int32_t handle);
    float DirectRateLocked(const Sensor* sensor) const;
    void StopDirectLocked(DirectChannel* channel, int32_t sensor_handle);
    void WriteDirectLocked(Sensor* sensor, const V2_1::Event& event);
    void Post(Events* events);

    std::mutex mutex_;
    sp<IHalProxyCallback> callback_;
    SscServiceWatcher watcher_;
    SscService service_;
    bool service_up_ = false;
    // The sensor core can hold events while the tablet sleeps
    bool sleep_state_shared_ = false;
    // After the sensor core's service came back, or refused to stream: its
    // sensors, to look up again before streaming, until this time
    // (MonotonicMs)
    bool rediscover_ = false;
    int64_t rediscover_until_ = 0;
    std::vector<std::unique_ptr<Stream>> streams_;
    std::vector<std::unique_ptr<Sensor>> sensors_;
    std::vector<std::unique_ptr<DirectChannel>> channels_;
    int32_t next_channel_ = 1;
    SscSample sample_;  // each event's, on the loop's thread
    ::android::base::unique_fd wake_;
    ::android::base::unique_fd epoll_;
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace gts6lwifi::sensors
