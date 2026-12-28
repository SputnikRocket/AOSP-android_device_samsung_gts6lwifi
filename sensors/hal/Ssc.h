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

/*
 * A client of Qualcomm's sensor core (SSC, "SEE"), which runs on the SLPI:
 * the sensors' drivers and the algorithms that fuse their data (rotation
 * vectors, step counting, motion detection and so on).
 *
 * Its QMI service (400) takes requests and sends events as Protocol Buffers
 * messages, one QMI request or indication each. Every sensor has an ID (a
 * 128-bit SUID); the "suid" sensor, whose SUID is fixed, finds the others by
 * their data type ("accel", "gyro", "rotv"...), and each sensor describes
 * itself with its attributes (name, vendor, rates, ranges...).
 *
 * The protocol, as libqmi and libssc (Linux Mobile) document it from mainline
 * devices (only these facts are taken from them, not their code):
 *  - QMI message 0x20 (request): TLV 0x01, the request (a 16-bit length,
 *    then the message); TLV 0x10, the size of the reports (1, large).
 *    Response: TLV 0x02, the result; TLV 0x10, the client's ID.
 *  - QMI indications 0x21 (small) and 0x22 (large): TLV 0x01, the client's
 *    ID; TLV 0x02, the events (a 16-bit length, then the message).
 *  - The request: { 1 SUID { 1 low, 2 high (fixed64) }, 2 message ID
 *    (fixed32), 3 { 1 processor (1, the application processor), 2 delivery
 *    (0, waking the processor; 1, once it is awake) }, 4 { 1 batching { 1 period, in
 *    microseconds (fixed32) }, 2 the message, 3 passive } }.
 *  - The events: { 1 SUID, 2 (repeated) { 1 message ID (fixed32),
 *    2 timestamp (fixed64, in ticks of the 19.2 MHz system counter),
 *    3 the message } }.
 */

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gts6lwifi::sensors {

// The sensor core's QMI service
constexpr uint32_t kSscService = 400;

// Messages common to all sensors. Flushes and errors aren't in libssc; their
// IDs here are those of stock's HAL. The HAL completes a flush on its own if
// no flush event comes, and logs errors.
constexpr uint32_t kMsgAttributesRequest = 1;
constexpr uint32_t kMsgFlushRequest = 2;
constexpr uint32_t kMsgDisableRequest = 10;
constexpr uint32_t kMsgAttributesEvent = 128;
constexpr uint32_t kMsgFlushEvent = 129;
constexpr uint32_t kMsgErrorEvent = 130;
// The "suid" sensor's: { 1 data type, 2 register for updates, 3 the default
// sensor only } and { 1 data type, 2 (repeated) SUID }
constexpr uint32_t kMsgSuidRequest = 512;
constexpr uint32_t kMsgSuidEvent = 768;
// Streaming sensors' (sns_std_sensor): a stream at a sample rate
// ({ 1 rate, in Hz }), or one that reports changes only ({}); the
// configuration a physical sensor took; the data ({ 1 (repeated) values,
// 2 accuracy })
constexpr uint32_t kMsgStreamRequest = 513;
constexpr uint32_t kMsgOnChangeRequest = 514;
// Stock's algorithms' (Samsung's): a request for one, { 1 the rate it runs
// at, in Hz }, instead of those two. Its events, with the ID of data, are
// { 3 the values, as bytes }.
constexpr uint32_t kMsgAlgorithmRequest = 512;
// The persistent motion detector's (sns_psmd): a request for one event,
// { 1 of the tablet at rest (0) or moving (1) }
constexpr uint32_t kMsgDetectionRequest = 512;
constexpr uint32_t kMsgConfigEvent = 768;
constexpr uint32_t kMsgSensorEvent = 1025;
// The proximity sensors': { 1 near (1) or far (0), 2 its reading, 3 accuracy }
constexpr uint32_t kMsgProximityEvent = 769;

// Attributes
enum SscAttribute : int32_t {
    kAttrName = 0,
    kAttrVendor = 1,
    kAttrType = 2,
    kAttrAvailable = 3,
    kAttrVersion = 4,
    kAttrRates = 6,
    kAttrResolutions = 7,
    kAttrFifoSize = 8,
    kAttrActiveCurrent = 9,
    kAttrRanges = 11,
    kAttrStreamType = 16,
    kAttrHardwareId = 18,
    kAttrRigidBody = 19,
    kAttrPhysicalSensor = 21,
    kAttrSelectedResolution = 23,
    kAttrSelectedRange = 24,
};

// How a sensor reports (kAttrStreamType)
enum SscStreamType : int {
    kStreamContinuous = 0,
    kStreamOnChange = 1,
    kStreamSingleOutput = 2,
};

// Whether a client's events wake the application processor
enum class SscDelivery : uint32_t {
    kWakeup = 0,
    // The sensor core holds them while the processor sleeps, which the
    // kernel has to tell it (SleepStateShared())
    kNoWakeup = 1,
};

struct Suid {
    uint64_t low = 0;
    uint64_t high = 0;

    bool operator==(const Suid& other) const { return low == other.low && high == other.high; }
    bool operator<(const Suid& other) const {
        return high != other.high ? high < other.high : low < other.low;
    }
    std::string ToString() const;
};

// The "suid" sensor's
constexpr Suid kSuidLookupSuid = {0xababababababababULL, 0xababababababababULL};

struct SscEvent {
    uint32_t msg_id = 0;
    uint64_t timestamp = 0;
    std::string_view payload;
};

// A sensor, as the sensor core describes it
struct SscSensorInfo {
    Suid suid;
    std::string data_type;  // as it was looked up
    std::string name;
    std::string vendor;
    int64_t version = 0;
    bool available = true;
    int stream_type = kStreamContinuous;
    std::vector<float> rates;
    std::vector<float> resolutions;
    float selected_resolution = 0;
    std::vector<std::pair<float, float>> ranges;
    bool has_selected_range = false;
    std::pair<float, float> selected_range;
    float active_current_ua = 0;
    int64_t fifo_size = 0;
    bool physical = false;
    int64_t hardware_id = -1;
    int64_t rigid_body = -1;

    std::string ToString() const;
};

// Where the sensor core's service is
struct SscService {
    uint32_t node = 0;
    uint32_t port = 0;
};

// Watches the QRTR name service for the sensor core's service, which goes
// away when the SLPI restarts and comes back with it
class SscServiceWatcher {
  public:
    enum class Change { kNone, kUp, kDown };

    ~SscServiceWatcher();
    bool Open();
    int fd() const { return fd_; }
    // Reads one notification from the name service
    Change Read(SscService* service);
    // Waits for the service, up to timeout_ms
    bool WaitForService(SscService* service, int timeout_ms);

  private:
    int fd_ = -1;
};

// A QMI client of the sensor core's service. Like Qualcomm's sensors HAL
// and libssc, the HAL opens one for each sensor it streams.
class SscClient {
  public:
    using EventCallback = std::function<void(const Suid&, const SscEvent&)>;

    explicit SscClient(const SscService& service) : service_(service) {}
    ~SscClient();
    SscClient(const SscClient&) = delete;
    SscClient& operator=(const SscClient&) = delete;

    bool Open();
    int fd() const { return fd_; }
    // With a batch period, the sensor core sends its events at most that
    // much later, several at a time. The delivery is the client's: its last
    // request's holds for all.
    bool Send(const Suid& suid, uint32_t msg_id, std::string_view payload = {},
              uint32_t batch_period_us = 0, SscDelivery delivery = SscDelivery::kWakeup);
    // Reads what the socket has, if anything, calling on_event for each of
    // the sensor core's events, and setting *refused if it refused a
    // request; false if the socket failed
    bool Receive(const EventCallback& on_event, bool* refused = nullptr);
    // Receives until done() or the deadline
    void ReceiveUntil(const EventCallback& on_event, const std::function<bool()>& done,
                      int timeout_ms);

  private:
    void HandleIndication(std::string_view tlvs, const EventCallback& on_event);

    SscService service_;
    int fd_ = -1;
    uint16_t txn_ = 0;
    std::vector<char> buf_;
    std::vector<SscEvent> events_;  // an indication's
};

// Looks up the default sensor of each data type, then its attributes; the
// sensors found, in the order of data_types
std::vector<SscSensorInfo> DiscoverSensors(const SscService& service,
                                           const std::vector<std::string>& data_types,
                                           int timeout_ms);

// An event's values: by field, and all of them in order. Decoding event
// after event into the same sample reuses its buffers.
class SscSample {
  public:
    void Decode(std::string_view payload);
    // A field's values; null if it has none
    const std::vector<float>* Field(uint32_t number) const;
    const std::vector<float>& all() const { return all_; }

  private:
    // This event's fields are the first field_count_; the others are kept
    // for their buffers
    std::vector<std::pair<uint32_t, std::vector<float>>> fields_;
    size_t field_count_ = 0;
    std::vector<float> all_;
};

// Whether the kernel tells the SLPI when the application processor sleeps
bool SleepStateShared();

// The sensor core's timestamps (the system counter's ticks) as
// CLOCK_BOOTTIME, Android's sensor event time base
int64_t SscTimestampToBoottimeNs(uint64_t ticks);
int64_t BoottimeNs();

}  // namespace gts6lwifi::sensors
