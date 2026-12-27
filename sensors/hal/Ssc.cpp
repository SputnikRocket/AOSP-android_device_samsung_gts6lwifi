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

#define LOG_TAG "sensors-ssc"

#include "Ssc.h"

#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/qrtr.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cinttypes>
#include <map>
#include <set>

#include <android-base/stringprintf.h>
#include <log/log.h>

#include "Protobuf.h"

#ifndef AF_QIPCRTR
#define AF_QIPCRTR 42
#endif

namespace gts6lwifi::sensors {

using ::android::base::StringPrintf;

namespace {

// QMI over QRTR: a header, then type-length-value fields
constexpr uint8_t kQmiRequest = 0;
constexpr uint8_t kQmiResponse = 2;
constexpr uint8_t kQmiIndication = 4;
constexpr size_t kQmiHeaderSize = 7;  // type, transaction, message, length

constexpr uint16_t kQmiSscControl = 0x20;
constexpr uint16_t kQmiSscReportSmall = 0x21;
constexpr uint16_t kQmiSscReportLarge = 0x22;

constexpr uint8_t kTlvRequest = 0x01;
constexpr uint8_t kTlvReportType = 0x10;
constexpr uint8_t kReportLarge = 1;
constexpr uint8_t kTlvResult = 0x02;
constexpr uint8_t kTlvResponse = 0x11;
constexpr uint8_t kTlvEvents = 0x02;

// The request's client configuration: the application processor's
constexpr uint32_t kProcessorApps = 1;

// The kernel's SMP2P sleep state device, once its driver has it
constexpr char kSleepStateDevice[] =
        "/sys/bus/platform/drivers/qcom_smp2p_sleepstate/slpi-sleepstate";

uint16_t Le16(const char* p) {
    return static_cast<uint16_t>(static_cast<uint8_t>(p[0]) | static_cast<uint8_t>(p[1]) << 8);
}

uint32_t Le32(const char* p) {
    return Le16(p) | static_cast<uint32_t>(Le16(p + 2)) << 16;
}

void PutLe16(std::string* s, uint16_t v) {
    s->push_back(static_cast<char>(v));
    s->push_back(static_cast<char>(v >> 8));
}

// Calls fn(type, value) for each TLV
template <typename Fn>
void ForEachTlv(std::string_view tlvs, Fn fn) {
    size_t pos = 0;
    while (tlvs.size() - pos >= 3) {
        uint8_t type = static_cast<uint8_t>(tlvs[pos]);
        uint16_t len = Le16(tlvs.data() + pos + 1);
        pos += 3;
        if (len > tlvs.size() - pos) {
            ALOGW("Truncated QMI TLV 0x%02x", type);
            return;
        }
        fn(type, tlvs.substr(pos, len));
        pos += len;
    }
}

// A QMI array of bytes: a 16-bit length, then the bytes
std::string_view QmiBytes(std::string_view value) {
    if (value.size() < 2) return {};
    uint16_t len = Le16(value.data());
    if (len > value.size() - 2) return {};
    return value.substr(2, len);
}

std::string EncodeSuid(const Suid& suid) {
    return ProtoWriter().Fixed64(1, suid.low).Fixed64(2, suid.high).data();
}

Suid DecodeSuid(std::string_view message) {
    Suid suid;
    ProtoReader reader(message);
    ProtoField field;
    while (reader.Next(&field)) {
        if (field.number == 1 && field.type == WireType::kFixed64) suid.low = field.value;
        if (field.number == 2 && field.type == WireType::kFixed64) suid.high = field.value;
    }
    return suid;
}

int64_t MonotonicMs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

// An attribute's values: { 1 (repeated) { 1 an array of values, 2 string,
// 3 float, 4 integer (sfixed64), 5 bool } }
struct AttrValue {
    std::string str;
    bool has_number = false;
    float number = 0;
    bool has_bool = false;
    bool boolean = false;
    std::vector<float> array;  // a value that is an array (ranges)
};

std::vector<AttrValue> DecodeAttrValues(std::string_view message) {
    std::vector<AttrValue> values;
    ProtoReader reader(message);
    ProtoField field;
    while (reader.Next(&field)) {
        if (field.number != 1 || field.type != WireType::kLength) continue;
        AttrValue value;
        ProtoReader value_reader(field.bytes);
        ProtoField v;
        while (value_reader.Next(&v)) {
            switch (v.number) {
                case 1:
                    if (v.type == WireType::kLength) {
                        for (const AttrValue& element : DecodeAttrValues(v.bytes))
                            if (element.has_number) value.array.push_back(element.number);
                    }
                    break;
                case 2:
                    // The sensor core's strings carry their terminating NUL,
                    // which would end the name where Android appends to it
                    // ("ak0991x" for both magnetometers)
                    if (v.type == WireType::kLength) {
                        std::string_view s = v.bytes;
                        s = s.substr(0, s.find('\0'));
                        value.str = std::string(s);
                    }
                    break;
                case 3:
                    if (v.type == WireType::kFixed32) {
                        value.has_number = true;
                        value.number = v.AsFloat();
                    }
                    break;
                case 4:
                    if (v.type != WireType::kLength) {
                        value.has_number = true;
                        value.number = static_cast<float>(v.AsInt());
                    }
                    break;
                case 5:
                    value.has_bool = true;
                    value.boolean = v.value != 0;
                    break;
            }
        }
        values.push_back(std::move(value));
    }
    return values;
}

// The attributes event: { 1 (repeated) { 1 ID, 2 values } }
void DecodeAttributes(std::string_view message, SscSensorInfo* info) {
    ProtoReader reader(message);
    ProtoField field;
    while (reader.Next(&field)) {
        if (field.number != 1 || field.type != WireType::kLength) continue;
        int64_t id = -1;
        std::vector<AttrValue> values;
        ProtoReader attr_reader(field.bytes);
        ProtoField a;
        while (attr_reader.Next(&a)) {
            if (a.number == 1 && a.type != WireType::kLength) id = a.AsInt();
            if (a.number == 2 && a.type == WireType::kLength) values = DecodeAttrValues(a.bytes);
        }
        if (values.empty()) continue;
        const AttrValue& first = values.front();
        switch (id) {
            case kAttrName:
                info->name = first.str;
                break;
            case kAttrVendor:
                info->vendor = first.str;
                break;
            case kAttrType:
                if (!first.str.empty() && first.str != info->data_type)
                    ALOGI("%s: the sensor's data type is %s", info->data_type.c_str(),
                          first.str.c_str());
                break;
            case kAttrAvailable:
                if (first.has_bool) info->available = first.boolean;
                break;
            case kAttrVersion:
                if (first.has_number) info->version = static_cast<int64_t>(first.number);
                break;
            case kAttrRates:
                for (const AttrValue& v : values)
                    if (v.has_number && v.number > 0) info->rates.push_back(v.number);
                break;
            case kAttrResolutions:
                for (const AttrValue& v : values)
                    if (v.has_number && v.number > 0) info->resolutions.push_back(v.number);
                break;
            case kAttrFifoSize:
                if (first.has_number) info->fifo_size = static_cast<int64_t>(first.number);
                break;
            case kAttrActiveCurrent:
                for (const AttrValue& v : values)
                    if (v.has_number)
                        info->active_current_ua = std::max(info->active_current_ua, v.number);
                break;
            case kAttrRanges:
                for (const AttrValue& v : values)
                    if (v.array.size() >= 2) info->ranges.emplace_back(v.array[0], v.array[1]);
                break;
            case kAttrStreamType:
                if (first.has_number) info->stream_type = static_cast<int>(first.number);
                break;
            case kAttrHardwareId:
                if (first.has_number) info->hardware_id = static_cast<int64_t>(first.number);
                break;
            case kAttrRigidBody:
                if (first.has_number) info->rigid_body = static_cast<int64_t>(first.number);
                break;
            case kAttrPhysicalSensor:
                if (first.has_bool) info->physical = first.boolean;
                break;
            case kAttrSelectedResolution:
                if (first.has_number) info->selected_resolution = first.number;
                break;
            case kAttrSelectedRange:
                if (first.array.size() >= 2) {
                    info->has_selected_range = true;
                    info->selected_range = {first.array[0], first.array[1]};
                }
                break;
        }
    }
}

}  // namespace

std::string Suid::ToString() const {
    return StringPrintf("%016" PRIx64 "%016" PRIx64, high, low);
}

std::string SscSensorInfo::ToString() const {
    std::string s =
            StringPrintf("%s: \"%s\" by \"%s\", v%" PRId64 ", SUID %s, %s%s", data_type.c_str(),
                         name.c_str(), vendor.c_str(), version, suid.ToString().c_str(),
                         stream_type == kStreamContinuous ? "continuous"
                         : stream_type == kStreamOnChange ? "on-change"
                                                          : "single output",
                         physical ? ", physical" : "");
    if (!rates.empty()) {
        s += ", rates";
        for (float r : rates) s += StringPrintf(" %g", r);
    }
    if (has_selected_range)
        s += StringPrintf(", range %g..%g", selected_range.first, selected_range.second);
    else if (!ranges.empty())
        s += StringPrintf(", range %g..%g", ranges.back().first, ranges.back().second);
    if (selected_resolution > 0)
        s += StringPrintf(", resolution %g", selected_resolution);
    else if (!resolutions.empty())
        s += StringPrintf(", resolution %g", resolutions.front());
    if (active_current_ua > 0) s += StringPrintf(", %g uA", active_current_ua);
    if (fifo_size > 0) s += StringPrintf(", FIFO %" PRId64, fifo_size);
    if (hardware_id >= 0) s += StringPrintf(", hardware %" PRId64, hardware_id);
    if (!available) s += ", unavailable";
    return s;
}

SscServiceWatcher::~SscServiceWatcher() {
    if (fd_ >= 0) close(fd_);
}

bool SscServiceWatcher::Open() {
    fd_ = socket(AF_QIPCRTR, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd_ < 0) {
        ALOGE("Can't open a QRTR socket: %s", strerror(errno));
        return false;
    }
    sockaddr_qrtr local = {};
    socklen_t len = sizeof(local);
    if (getsockname(fd_, reinterpret_cast<sockaddr*>(&local), &len) < 0) {
        ALOGE("Can't find the QRTR node: %s", strerror(errno));
        return false;
    }
    // Asks the name service for the sensor core's service, and to be told
    // when it comes and goes
    qrtr_ctrl_pkt pkt = {};
    pkt.cmd = htole32(QRTR_TYPE_NEW_LOOKUP);
    pkt.server.service = htole32(kSscService);
    pkt.server.instance = 0;
    sockaddr_qrtr ns = {};
    ns.sq_family = AF_QIPCRTR;
    ns.sq_node = local.sq_node;
    ns.sq_port = QRTR_PORT_CTRL;
    if (sendto(fd_, &pkt, sizeof(pkt), 0, reinterpret_cast<sockaddr*>(&ns), sizeof(ns)) < 0) {
        ALOGE("Can't ask the QRTR name service for the sensor core: %s", strerror(errno));
        return false;
    }
    return true;
}

SscServiceWatcher::Change SscServiceWatcher::Read(SscService* service) {
    qrtr_ctrl_pkt pkt = {};
    ssize_t n = recv(fd_, &pkt, sizeof(pkt), MSG_DONTWAIT);
    if (n < static_cast<ssize_t>(sizeof(pkt))) return Change::kNone;
    uint32_t cmd = le32toh(pkt.cmd);
    uint32_t svc = le32toh(pkt.server.service);
    if (svc != kSscService) return Change::kNone;  // also the end of the list (all zero)
    if (cmd == QRTR_TYPE_NEW_SERVER) {
        service->node = le32toh(pkt.server.node);
        service->port = le32toh(pkt.server.port);
        ALOGI("Sensor core service at %u:%u", service->node, service->port);
        return Change::kUp;
    }
    if (cmd == QRTR_TYPE_DEL_SERVER) {
        ALOGW("Sensor core service gone (the SLPI stopped)");
        return Change::kDown;
    }
    return Change::kNone;
}

bool SscServiceWatcher::WaitForService(SscService* service, int timeout_ms) {
    int64_t deadline = MonotonicMs() + timeout_ms;
    for (;;) {
        int64_t left = deadline - MonotonicMs();
        if (left <= 0) return false;
        pollfd pfd = {fd_, POLLIN, 0};
        int ret = poll(&pfd, 1, static_cast<int>(left));
        if (ret < 0 && errno != EINTR) return false;
        if (ret > 0 && Read(service) == Change::kUp) return true;
    }
}

SscClient::~SscClient() {
    if (fd_ >= 0) close(fd_);
}

bool SscClient::Open() {
    fd_ = socket(AF_QIPCRTR, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd_ < 0) {
        ALOGE("Can't open a QRTR socket: %s", strerror(errno));
        return false;
    }
    buf_.resize(65536);
    return true;
}

bool SscClient::Send(const Suid& suid, uint32_t msg_id, std::string_view payload,
                     uint32_t batch_period_us, SscDelivery delivery) {
    ProtoWriter std_request;
    if (batch_period_us > 0) std_request.Bytes(1, ProtoWriter().Fixed32(1, batch_period_us).data());
    std_request.Bytes(2, payload);

    std::string request = ProtoWriter()
                                  .Bytes(1, EncodeSuid(suid))
                                  .Fixed32(2, msg_id)
                                  .Bytes(3, ProtoWriter()
                                                    .Varint(1, kProcessorApps)
                                                    .Varint(2, static_cast<uint32_t>(delivery))
                                                    .data())
                                  .Bytes(4, std_request.data())
                                  .data();
    if (request.size() > UINT16_MAX - 16) return false;

    std::string tlvs;
    tlvs.push_back(static_cast<char>(kTlvRequest));
    PutLe16(&tlvs, static_cast<uint16_t>(request.size() + 2));
    PutLe16(&tlvs, static_cast<uint16_t>(request.size()));
    tlvs += request;
    tlvs.push_back(static_cast<char>(kTlvReportType));
    PutLe16(&tlvs, 1);
    tlvs.push_back(static_cast<char>(kReportLarge));

    std::string msg;
    msg.push_back(static_cast<char>(kQmiRequest));
    PutLe16(&msg, ++txn_);
    PutLe16(&msg, kQmiSscControl);
    PutLe16(&msg, static_cast<uint16_t>(tlvs.size()));
    msg += tlvs;

    sockaddr_qrtr to = {};
    to.sq_family = AF_QIPCRTR;
    to.sq_node = service_.node;
    to.sq_port = service_.port;
    if (sendto(fd_, msg.data(), msg.size(), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to)) < 0) {
        ALOGE("Can't send message %u to sensor %s: %s", msg_id, suid.ToString().c_str(),
              strerror(errno));
        return false;
    }
    return true;
}

bool SscClient::Receive(const EventCallback& on_event, bool* refused) {
    for (;;) {
        sockaddr_qrtr from = {};
        socklen_t from_len = sizeof(from);
        ssize_t n = recvfrom(fd_, buf_.data(), buf_.size(), MSG_DONTWAIT,
                             reinterpret_cast<sockaddr*>(&from), &from_len);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return true;
            if (errno == EINTR) continue;
            ALOGE("Can't receive from the sensor core: %s", strerror(errno));
            return false;
        }
        // The QRTR control port's (a client or node going away)
        if (from.sq_port == QRTR_PORT_CTRL) continue;
        if (n < static_cast<ssize_t>(kQmiHeaderSize)) continue;
        const char* p = buf_.data();
        uint8_t type = static_cast<uint8_t>(p[0]);
        uint16_t msg_id = Le16(p + 3);
        uint16_t len = Le16(p + 5);
        if (len > n - kQmiHeaderSize) {
            ALOGW("Truncated QMI message 0x%02x", msg_id);
            continue;
        }
        std::string_view tlvs(p + kQmiHeaderSize, len);
        if (type == kQmiResponse && msg_id == kQmiSscControl) {
            bool refusal = false;
            ForEachTlv(tlvs, [&refusal](uint8_t t, std::string_view v) {
                if (t == kTlvResult && v.size() >= 4 && Le16(v.data()) != 0) {
                    ALOGE("The sensor core refused a request: QMI error %u", Le16(v.data() + 2));
                    refusal = true;
                }
                if (t == kTlvResponse && v.size() >= 4 && Le32(v.data()) != 0) {
                    ALOGE("The sensor core refused a request: error %u", Le32(v.data()));
                    refusal = true;
                }
            });
            if (refusal && refused) *refused = true;
        } else if (type == kQmiIndication &&
                   (msg_id == kQmiSscReportSmall || msg_id == kQmiSscReportLarge)) {
            HandleIndication(tlvs, on_event);
        }
    }
}

void SscClient::HandleIndication(std::string_view tlvs, const EventCallback& on_event) {
    ForEachTlv(tlvs, [&](uint8_t type, std::string_view value) {
        if (type != kTlvEvents) return;
        // { 1 SUID, 2 (repeated) { 1 message ID, 2 timestamp, 3 message } }
        ProtoReader reader(QmiBytes(value));
        ProtoField field;
        Suid suid;
        events_.clear();
        while (reader.Next(&field)) {
            if (field.type != WireType::kLength) continue;
            if (field.number == 1) {
                suid = DecodeSuid(field.bytes);
            } else if (field.number == 2) {
                SscEvent event;
                ProtoReader event_reader(field.bytes);
                ProtoField f;
                while (event_reader.Next(&f)) {
                    if (f.number == 1 && f.type == WireType::kFixed32)
                        event.msg_id = static_cast<uint32_t>(f.value);
                    else if (f.number == 2 && f.type == WireType::kFixed64)
                        event.timestamp = f.value;
                    else if (f.number == 3 && f.type == WireType::kLength)
                        event.payload = f.bytes;
                }
                events_.push_back(event);
            }
        }
        if (reader.error()) ALOGW("Malformed event from the sensor core");
        for (const SscEvent& event : events_) on_event(suid, event);
    });
}

void SscClient::ReceiveUntil(const EventCallback& on_event, const std::function<bool()>& done,
                             int timeout_ms) {
    int64_t deadline = MonotonicMs() + timeout_ms;
    while (!done()) {
        int64_t left = deadline - MonotonicMs();
        if (left <= 0) return;
        pollfd pfd = {fd_, POLLIN, 0};
        int ret = poll(&pfd, 1, static_cast<int>(left));
        if (ret < 0 && errno != EINTR) return;
        if (ret > 0 && !Receive(on_event)) return;
    }
}

std::vector<SscSensorInfo> DiscoverSensors(const SscService& service,
                                           const std::vector<std::string>& data_types,
                                           int timeout_ms) {
    SscClient client(service);
    if (!client.Open()) return {};

    // The default sensor of each data type, all asked at once, as
    // Qualcomm's HAL does: the "suid" sensor answers every request, with no
    // SUID for a data type no sensor has
    for (const std::string& type : data_types) {
        std::string request = ProtoWriter().Bytes(1, type).Bool(2, false).Bool(3, true).data();
        client.Send(kSuidLookupSuid, kMsgSuidRequest, request);
    }
    std::map<std::string, Suid> found;
    std::set<std::string> answered;
    client.ReceiveUntil(
            [&](const Suid& suid, const SscEvent& event) {
                if (!(suid == kSuidLookupSuid) || event.msg_id != kMsgSuidEvent) return;
                std::string type;
                std::vector<Suid> suids;
                ProtoReader reader(event.payload);
                ProtoField field;
                while (reader.Next(&field)) {
                    if (field.type != WireType::kLength) continue;
                    if (field.number == 1) type = std::string(field.bytes);
                    if (field.number == 2) suids.push_back(DecodeSuid(field.bytes));
                }
                answered.insert(type);
                if (!suids.empty() && !found.count(type)) found[type] = suids.front();
            },
            [&] { return answered.size() >= data_types.size(); }, timeout_ms);
    ALOGI("The sensor core answered for %zu of %zu data types, and has %zu of them",
          answered.size(), data_types.size(), found.size());

    // Their attributes. Two data types can name one sensor: it is kept for
    // the first.
    std::vector<SscSensorInfo> sensors;
    std::set<Suid> seen;
    for (const std::string& type : data_types) {
        auto it = found.find(type);
        if (it == found.end() || seen.count(it->second)) continue;
        seen.insert(it->second);
        SscSensorInfo info;
        info.suid = it->second;
        info.data_type = type;
        sensors.push_back(info);
        client.Send(info.suid, kMsgAttributesRequest);
    }
    std::set<Suid> described;
    client.ReceiveUntil(
            [&](const Suid& suid, const SscEvent& event) {
                if (event.msg_id != kMsgAttributesEvent) return;
                for (SscSensorInfo& info : sensors) {
                    if (info.suid == suid && !described.count(suid)) {
                        DecodeAttributes(event.payload, &info);
                        described.insert(suid);
                    }
                }
            },
            [&] { return described.size() >= sensors.size(); }, timeout_ms);
    for (const SscSensorInfo& info : sensors) {
        if (!described.count(info.suid))
            ALOGW("%s: no attributes from the sensor core", info.data_type.c_str());
        ALOGI("%s", info.ToString().c_str());
    }
    return sensors;
}

const std::vector<float>* SscSample::Field(uint32_t number) const {
    for (size_t i = 0; i < field_count_; i++)
        if (fields_[i].first == number) return &fields_[i].second;
    return nullptr;
}

void SscSample::Decode(std::string_view payload) {
    all_.clear();
    field_count_ = 0;
    ProtoReader reader(payload);
    ProtoField field;
    while (reader.Next(&field)) {
        // The field's values so far, or a new field's, in a buffer an
        // earlier event left
        size_t i = 0;
        while (i < field_count_ && fields_[i].first != field.number) i++;
        if (i == field_count_) {
            if (i == fields_.size()) fields_.emplace_back();
            fields_[i].first = field.number;
            fields_[i].second.clear();
        }
        std::vector<float>& values = fields_[i].second;
        const size_t before = values.size();
        if (field.type == WireType::kLength)
            AppendFloats(field, &values);  // packed floats; other messages are left out
        else
            values.push_back(field.AsNumber());
        if (values.size() == before) continue;
        if (i == field_count_) field_count_++;
        all_.insert(all_.end(), values.begin() + static_cast<ptrdiff_t>(before), values.end());
    }
}

bool SleepStateShared() {
    return faccessat(AT_FDCWD, kSleepStateDevice, F_OK, AT_SYMLINK_NOFOLLOW) == 0;
}

int64_t BoottimeNs() {
    timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

#if defined(__aarch64__)
namespace {

uint64_t ReadCounter() {
    uint64_t ticks;
    asm volatile("isb; mrs %0, cntvct_el0" : "=r"(ticks)::"memory");
    return ticks;
}

uint64_t CounterFrequency() {
    uint64_t freq;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    return freq ? freq : 19200000;
}

int64_t TicksToNs(uint64_t ticks, uint64_t freq) {
    return static_cast<int64_t>((ticks / freq) * 1000000000ULL +
                                (ticks % freq) * 1000000000ULL / freq);
}

}  // namespace

// The sensor core stamps events with the system counter, which the
// application processor's timer reads too (cntvct_el0, from user space as
// for the vDSO): the offset to CLOCK_BOOTTIME, taken now, converts them.
// It changes when the processor suspends, so it is taken for every event.
int64_t SscTimestampToBoottimeNs(uint64_t ticks) {
    static const uint64_t freq = CounterFrequency();
    int64_t best_window = INT64_MAX;
    int64_t offset = 0;
    for (int i = 0; i < 3; i++) {
        uint64_t before = ReadCounter();
        int64_t now = BoottimeNs();
        uint64_t after = ReadCounter();
        int64_t window = static_cast<int64_t>(after - before);
        if (window < best_window) {
            best_window = window;
            offset = now - TicksToNs(before + (after - before) / 2, freq);
        }
    }
    return TicksToNs(ticks, freq) + offset;
}
#else
int64_t SscTimestampToBoottimeNs(uint64_t) {
    return BoottimeNs();
}
#endif

}  // namespace gts6lwifi::sensors
