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

#define LOG_TAG "WifiHalGts6lwifi"

#include "nan.h"

#include <errno.h>
#include <net/if.h>
#include <poll.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include <log/log.h>
#include <netlink/attr.h>
#include <netlink/genl/ctrl.h>
#include <netlink/genl/genl.h>
#include <netlink/msg.h>

#include "interface.h"
#include "nl80211.h"

namespace {

// The driver's vendor command and event: see the kernel's ath10k/nan.h
constexpr uint32_t kVendorIdQca = 0x001374;
constexpr uint32_t kSubcmdNan = 171;
constexpr int kAttrCmdData = 1;

// Of the 2.4 GHz band's discovery channel
constexpr uint32_t kDefaultFreq = 2437;

// In place of an id: a new publish or subscribe session
constexpr uint16_t kNewSession = 0xffff;

// The HAL's interface has a signed byte for a session, and the service extends
// its sign in requests to end one: undo that for the numbers from 128 on, which
// the firmware gives to subscriptions
constexpr uint16_t sessionOf(uint16_t id) {
    return id & UINT8_MAX;
}

/*
 * The firmware's messages: a header, parameters of a fixed length that depend
 * on the message, then TLVs. All little endian, as the CPU is.
 */

constexpr uint16_t kVersion = 1;

enum MessageId : uint16_t {
    MSG_ERROR_RSP = 0,
    MSG_CONFIG_REQ = 1,
    MSG_CONFIG_RSP = 2,
    MSG_PUBLISH_REQ = 3,
    MSG_PUBLISH_RSP = 4,
    MSG_PUBLISH_CANCEL_REQ = 5,
    MSG_PUBLISH_CANCEL_RSP = 6,
    MSG_PUBLISH_TERMINATED = 8,
    MSG_SUBSCRIBE_REQ = 9,
    MSG_SUBSCRIBE_RSP = 10,
    MSG_SUBSCRIBE_CANCEL_REQ = 11,
    MSG_SUBSCRIBE_CANCEL_RSP = 12,
    MSG_MATCH = 13,
    MSG_MATCH_EXPIRED = 14,
    MSG_SUBSCRIBE_TERMINATED = 15,
    MSG_DISCOVERY_ENGINE = 16,
    MSG_FOLLOWUP_REQ = 17,
    MSG_FOLLOWUP_RSP = 18,
    MSG_FOLLOWUP = 19,
    MSG_ENABLE_REQ = 22,
    MSG_ENABLE_RSP = 23,
    MSG_DISABLE_REQ = 24,
    MSG_DISABLE_RSP = 25,
    MSG_DISABLED = 26,
    MSG_CAPABILITIES_REQ = 33,
    MSG_CAPABILITIES_RSP = 34,
    MSG_FOLLOWUP_SENT = 35,
};

enum TlvType : uint16_t {
    TLV_SERVICE_NAME = 0,
    TLV_SDF_MATCH_FILTER = 1,
    TLV_TX_MATCH_FILTER = 2,
    TLV_RX_MATCH_FILTER = 3,
    TLV_SERVICE_SPECIFIC_INFO = 4,
    TLV_2G_COMMITTED_DW = 13,
    TLV_5G_COMMITTED_DW = 14,
    TLV_ACCEPT_POLICY = 17,
    TLV_CIPHER_SUITE = 18,
    TLV_SCID = 19,
    TLV_PMK = 20,
    TLV_SDEA_CTRL = 21,
    TLV_RANGING_CONFIG = 22,
    TLV_DISCOVERY_INDICATIONS = 23,
    TLV_RANGING_RESULT = 25,
    TLV_PASSPHRASE = 27,
    TLV_EXTENDED_SERVICE_SPECIFIC_INFO = 28,
    TLV_2G_SUPPORT = 4096,
    TLV_2G_BEACON = 4097,
    TLV_2G_SDF = 4098,
    TLV_2G_RSSI_CLOSE = 4099,
    TLV_2G_RSSI_MIDDLE = 4100,
    TLV_2G_RSSI_PROXIMITY = 4101,
    TLV_5G_SUPPORT = 4102,
    TLV_5G_BEACON = 4103,
    TLV_5G_SDF = 4104,
    TLV_5G_RSSI_CLOSE = 4105,
    TLV_5G_RSSI_MIDDLE = 4106,
    TLV_5G_RSSI_PROXIMITY = 4107,
    TLV_SID_BEACON = 4108,
    TLV_HOP_COUNT_LIMIT = 4109,
    TLV_MASTER_PREFERENCE = 4110,
    TLV_CLUSTER_ID_LOW = 4111,
    TLV_CLUSTER_ID_HIGH = 4112,
    TLV_RSSI_WINDOW = 4113,
    TLV_OUI = 4114,
    TLV_SOURCE_MAC = 4115,
    TLV_CLUSTER_ATTRIBUTE_IN_SDF = 4116,
    TLV_SOCIAL_CHANNEL_SCAN = 4117,
    TLV_HOP_COUNT_FORCE = 4122,
    TLV_RANDOM_FACTOR_FORCE = 4123,
    TLV_BEACON_INTERVAL = 4129,
    TLV_2G_CHANNEL = 4131,
    TLV_5G_CHANNEL = 4132,
    TLV_MAC_RANDOM_INTERVAL = 4133,
    TLV_SUBSCRIBE_SID_BEACON = 4135,
    TLV_DW_EARLY_TERMINATION = 4136,
    TLV_CHAINS = 4137,
    TLV_DEVICE_RANGING = 4138,
    TLV_MAC_ADDRESS = 8194,
    TLV_RSSI = 8195,
    TLV_EVENT_MAC_ADDRESS = 12288,
    TLV_EVENT_STARTED_CLUSTER = 12289,
    TLV_EVENT_JOINED_CLUSTER = 12290,
};

struct Header {
    uint16_t info;  // the version in bits 0 to 3, then the MessageId
    uint16_t len;   // of the message, with this header
    uint16_t handle;
    uint16_t transaction_id;
} __attribute__((packed));

struct TlvHeader {
    uint16_t type;
    uint16_t len;  // of what follows
} __attribute__((packed));

struct SessionParams {
    uint16_t ttl;
    uint16_t period;
    uint32_t flags;  // PUBLISH_* or SUBSCRIBE_*
} __attribute__((packed));

constexpr uint32_t PUBLISH_REPLIED_IND = 1 << 0;
constexpr int PUBLISH_TYPE_SHIFT = 1;
constexpr uint32_t PUBLISH_TX_UNICAST = 1 << 3;
constexpr uint32_t PUBLISH_RSSI_THRESHOLD = 1 << 4;
constexpr int PUBLISH_MATCH_ALG_SHIFT = 6;
constexpr int PUBLISH_COUNT_SHIFT = 8;
constexpr int PUBLISH_CONNMAP_SHIFT = 16;
constexpr int PUBLISH_DISABLE_IND_SHIFT = 24;

constexpr uint32_t SUBSCRIBE_ACTIVE = 1 << 0;
constexpr uint32_t SUBSCRIBE_SRF_MAC = 1 << 1;
constexpr uint32_t SUBSCRIBE_SRF_INCLUDE = 1 << 2;
constexpr uint32_t SUBSCRIBE_SRF_SEND = 1 << 3;
constexpr uint32_t SUBSCRIBE_SSI_REQUIRED = 1 << 4;
constexpr int SUBSCRIBE_MATCH_ALG_SHIFT = 5;
constexpr int SUBSCRIBE_COUNT_SHIFT = 8;
constexpr uint32_t SUBSCRIBE_RSSI_THRESHOLD = 1 << 16;
constexpr int SUBSCRIBE_DISABLE_IND_SHIFT = 18;
constexpr int SUBSCRIBE_CONNMAP_SHIFT = 24;

// Bits 0 to 2 of a request's recv_indication_cfg: the end of the session, of a
// match, and received messages; they are in this order in the firmware's, too
constexpr uint32_t kDisableIndMask = 0x7;
constexpr uint32_t kDisableRepliedInd = 0x8;

// The service descriptor extension attribute's (SDEA) control parameters
constexpr uint32_t SDEA_DATA_PATH = 1 << 2;
constexpr uint32_t SDEA_DATA_PATH_MULTICAST = 1 << 3;
constexpr uint32_t SDEA_QOS = 1 << 5;
constexpr uint32_t SDEA_SECURITY = 1 << 6;
constexpr uint32_t SDEA_RANGING = 1 << 7;
constexpr uint32_t SDEA_RANGE_REPORT = 1 << 16;

struct RangingConfig {
    uint32_t resolution;
    uint32_t interval_ms;
    uint32_t indications;  // NAN_RANGING_INDICATE_*
    uint32_t ingress_mm;
    uint32_t egress_mm;
} __attribute__((packed));

struct FollowupParams {
    uint32_t match_handle;
    uint32_t flags;  // FOLLOWUP_*
} __attribute__((packed));

constexpr uint32_t FOLLOWUP_PRIORITY_NORMAL = 1;
constexpr uint32_t FOLLOWUP_PRIORITY_HIGH = 2;
constexpr uint32_t FOLLOWUP_FURTHER_AVAILABILITY = 1 << 4;
constexpr uint32_t FOLLOWUP_DISABLE_SENT_IND = 1 << 5;

struct Response {
    uint16_t status;
    uint16_t value;
} __attribute__((packed));

struct Reason {
    uint16_t reason;
    uint16_t reserved;
} __attribute__((packed));

struct MatchParams {
    uint32_t match_handle;
    uint32_t flags;  // MATCH_*
} __attribute__((packed));

constexpr uint32_t MATCH_IN_BEACON = 1 << 0;
constexpr uint32_t MATCH_OUT_OF_RESOURCE = 1 << 1;

struct ReceivedFollowupParams {
    uint32_t match_handle;
    uint32_t flags;  // bit 0: in further availability
} __attribute__((packed));

struct Capabilities {
    uint32_t status;
    uint32_t value;
    uint32_t max_clusters;
    uint32_t max_publishes;
    uint32_t max_subscribes;
    uint32_t max_service_name_len;
    uint32_t max_match_filter_len;
    uint32_t max_total_match_filter_len;
    uint32_t max_service_specific_info_len;
    uint32_t max_vsa_data_len;
    uint32_t max_mesh_data_len;
    uint32_t max_ndi_interfaces;
    uint32_t max_ndp_sessions;
    uint32_t max_app_info_len;
    uint32_t max_queued_followups;
    uint32_t ndp_bands;
    uint32_t cipher_suites;
    uint32_t max_scid_len;
    uint32_t flags;
    uint32_t max_subscribe_address;
} __attribute__((packed));

constexpr uint32_t CAPABILITY_NDP_SECURITY = 1 << 0;
constexpr int CAPABILITY_EXTENDED_SSI_LEN_SHIFT = 1;
constexpr uint32_t CAPABILITY_NDPE = 1 << 27;

struct Status {
    uint16_t firmware;
    NanStatusType status;
    const char* text;
};

// The rest are about a request's parameters
constexpr Status kStatuses[] = {
        {0, NAN_STATUS_SUCCESS, "success"},
        {1, NAN_STATUS_INTERNAL_FAILURE, "timeout"},
        {2, NAN_STATUS_INTERNAL_FAILURE, "discovery engine failure"},
        {6, NAN_STATUS_INVALID_PUBLISH_SUBSCRIBE_ID, "invalid session id"},
        {7, NAN_STATUS_NO_RESOURCE_AVAILABLE, "no space available"},
        {11, NAN_STATUS_INTERNAL_FAILURE, "being disabled"},
        {16, NAN_STATUS_INVALID_REQUESTOR_INSTANCE_ID, "invalid peer id"},
        {22, NAN_STATUS_NAN_NOT_ALLOWED, "not allowed"},
        {23, NAN_STATUS_NO_OTA_ACK, "not acknowledged by the peer"},
        {24, NAN_STATUS_PROTOCOL_FAILURE, "transmission failure"},
        {25, NAN_STATUS_ALREADY_ENABLED, "already enabled"},
        {26, NAN_STATUS_FOLLOWUP_QUEUE_FULL, "message queue full"},
        {8193, NAN_STATUS_SUCCESS, "timed out"},
        {8194, NAN_STATUS_SUCCESS, "ended by the user"},
        {8195, NAN_STATUS_INTERNAL_FAILURE, "failure"},
        {8196, NAN_STATUS_SUCCESS, "count reached"},
        // Also what the driver says when the firmware stops
        {8197, NAN_STATUS_INTERNAL_FAILURE, "discovery engine shut down"},
        {8198, NAN_STATUS_INTERNAL_FAILURE, "being disabled"},
        {9000, NAN_STATUS_UNSUPPORTED_CONCURRENCY_NAN_DISABLED, "unsupported concurrency"},
};

template <size_t N>
void setStatus(uint32_t firmware, NanStatusType* status, char (&text)[N]) {
    const auto* found = std::find_if(std::begin(kStatuses), std::end(kStatuses),
                                     [&](const Status& s) { return s.firmware == firmware; });

    if (found != std::end(kStatuses)) {
        *status = found->status;
        strlcpy(text, found->text, N);
    } else {
        *status = NAN_STATUS_INVALID_PARAM;
        snprintf(text, N, "invalid parameter (%u)", firmware);
    }
}

// A message to the firmware
class Request {
  public:
    Request(MessageId id, transaction_id transaction, uint16_t handle = 0) {
        add(Header{.info = static_cast<uint16_t>(kVersion | id << 4),
                   .len = 0,
                   .handle = handle,
                   .transaction_id = transaction});
    }

    template <typename T>
    void add(const T& params) {
        static_assert(std::is_trivially_copyable_v<T>);
        append(&params, sizeof(params));
    }

    void tlv(TlvType type, const void* value, size_t len) {
        add(TlvHeader{.type = type, .len = static_cast<uint16_t>(len)});
        append(value, len);
    }

    template <typename T>
    void tlv(TlvType type, T value) {
        static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
        tlv(type, &value, sizeof(value));
    }

    // Only if there is something in it
    void optionalTlv(TlvType type, const void* value, size_t len) {
        if (len) tlv(type, value, len);
    }

    const std::vector<uint8_t>& finish() {
        reinterpret_cast<Header*>(data_.data())->len = data_.size();
        return data_;
    }

  private:
    void append(const void* data, size_t len) {
        const auto* bytes = static_cast<const uint8_t*>(data);
        data_.insert(data_.end(), bytes, bytes + len);
    }

    std::vector<uint8_t> data_;
};

// Takes a message from the firmware apart, from its start to its end
class Reader {
  public:
    explicit Reader(const std::vector<uint8_t>& data) : data_(data) {}

    template <typename T>
    std::optional<T> get() {
        static_assert(std::is_trivially_copyable_v<T>);
        T value;

        if (data_.size() - pos_ < sizeof(value)) return std::nullopt;
        memcpy(&value, data_.data() + pos_, sizeof(value));
        pos_ += sizeof(value);
        return value;
    }

    // Calls @handle with each TLV's type, value and length
    template <typename F>
    void forEachTlv(F handle) {
        while (const auto tlv = get<TlvHeader>()) {
            if (data_.size() - pos_ < tlv->len) return;
            handle(tlv->type, data_.data() + pos_, tlv->len);
            pos_ += tlv->len;
        }
    }

  private:
    const std::vector<uint8_t>& data_;
    size_t pos_ = 0;
};

template <typename T>
void copyValue(const uint8_t* value, size_t len, T* out) {
    memcpy(out, value, std::min(len, sizeof(*out)));
}

template <size_t N, typename Len>
void copyArray(const uint8_t* value, size_t len, uint8_t (&out)[N], Len* out_len) {
    *out_len = std::min(len, N);
    memcpy(out, value, *out_len);
}

// Gives the firmware's messages to the callbacks
class Dispatcher {
  public:
    explicit Dispatcher(const NanCallbackHandler& handlers) : handlers_(handlers) {}

    void dispatch(const std::vector<uint8_t>& message) const {
        Reader reader(message);

        const auto header = reader.get<Header>();
        if (!header) return;

        switch (header->info >> 4) {
            case MSG_ERROR_RSP:
                return onResponse(*header, reader, NAN_RESPONSE_ERROR);
            case MSG_CONFIG_RSP:
                return onResponse(*header, reader, NAN_RESPONSE_CONFIG);
            case MSG_PUBLISH_RSP:
                return onResponse(*header, reader, NAN_RESPONSE_PUBLISH);
            case MSG_PUBLISH_CANCEL_RSP:
                return onResponse(*header, reader, NAN_RESPONSE_PUBLISH_CANCEL);
            case MSG_SUBSCRIBE_RSP:
                return onResponse(*header, reader, NAN_RESPONSE_SUBSCRIBE);
            case MSG_SUBSCRIBE_CANCEL_RSP:
                return onResponse(*header, reader, NAN_RESPONSE_SUBSCRIBE_CANCEL);
            case MSG_FOLLOWUP_RSP:
                return onResponse(*header, reader, NAN_RESPONSE_TRANSMIT_FOLLOWUP);
            case MSG_ENABLE_RSP:
                return onResponse(*header, reader, NAN_RESPONSE_ENABLED);
            case MSG_DISABLE_RSP:
                return onResponse(*header, reader, NAN_RESPONSE_DISABLED);
            case MSG_CAPABILITIES_RSP:
                return onCapabilities(*header, reader);
            case MSG_PUBLISH_TERMINATED:
                return onPublishTerminated(*header, reader);
            case MSG_SUBSCRIBE_TERMINATED:
                return onSubscribeTerminated(*header, reader);
            case MSG_MATCH:
                return onMatch(*header, reader);
            case MSG_MATCH_EXPIRED:
                return onMatchExpired(*header, reader);
            case MSG_DISCOVERY_ENGINE:
                return onDiscoveryEngine(reader);
            case MSG_FOLLOWUP:
                return onFollowup(*header, reader);
            case MSG_FOLLOWUP_SENT:
                return onFollowupSent(*header, reader);
            case MSG_DISABLED:
                return onDisabled(reader);
            default:
                ALOGV("Wi-Fi Aware: message %u ignored", header->info >> 4);
        }
    }

  private:
    void onResponse(const Header& header, Reader& reader, NanResponseType type) const {
        const auto response = reader.get<Response>();
        NanResponseMsg msg = {};

        if (!response || !handlers_.NotifyResponse) return;

        setStatus(response->status, &msg.status, msg.nan_error);
        if (msg.status != NAN_STATUS_SUCCESS)
            ALOGW("Wi-Fi Aware: request %u failed: %s (%u, %u)", header.transaction_id,
                  msg.nan_error, response->status, response->value);

        msg.response_type = type;
        if (type == NAN_RESPONSE_PUBLISH) msg.body.publish_response.publish_id = header.handle;
        if (type == NAN_RESPONSE_SUBSCRIBE)
            msg.body.subscribe_response.subscribe_id = header.handle;
        handlers_.NotifyResponse(header.transaction_id, &msg);
    }

    void onCapabilities(const Header& header, Reader& reader) const {
        const auto caps = reader.get<Capabilities>();
        NanResponseMsg msg = {};

        if (!caps || !handlers_.NotifyResponse) return;

        setStatus(caps->status, &msg.status, msg.nan_error);
        msg.response_type = NAN_GET_CAPABILITIES;

        NanCapabilities& out = msg.body.nan_capabilities;
        out.max_concurrent_nan_clusters = caps->max_clusters;
        out.max_publishes = caps->max_publishes;
        out.max_subscribes = caps->max_subscribes;
        out.max_service_name_len = caps->max_service_name_len;
        out.max_match_filter_len = caps->max_match_filter_len;
        out.max_total_match_filter_len = caps->max_total_match_filter_len;
        out.max_service_specific_info_len = caps->max_service_specific_info_len;
        out.max_vsa_data_len = caps->max_vsa_data_len;
        out.max_mesh_data_len = caps->max_mesh_data_len;
        out.max_app_info_len = caps->max_app_info_len;
        out.max_queued_transmit_followup_msgs = caps->max_queued_followups;
        // Others would need what the firmware can't do: public keys and pairing
        out.cipher_suites_supported =
                caps->cipher_suites &
                (NAN_CIPHER_SUITE_SHARED_KEY_128_MASK | NAN_CIPHER_SUITE_SHARED_KEY_256_MASK);
        out.max_scid_len = caps->max_scid_len;
        out.is_ndp_security_supported = caps->flags & CAPABILITY_NDP_SECURITY;
        out.max_sdea_service_specific_info_len =
                caps->flags >> CAPABILITY_EXTENDED_SSI_LEN_SHIFT & UINT16_MAX;
        out.ndpe_attr_supported = !!(caps->flags & CAPABILITY_NDPE);
        out.max_subscribe_address = caps->max_subscribe_address;
        // The driver has no data paths: no interfaces nor sessions for them
        ALOGI("Wi-Fi Aware: the firmware could have %u data interfaces, %u sessions",
              caps->max_ndi_interfaces, caps->max_ndp_sessions);
        handlers_.NotifyResponse(header.transaction_id, &msg);
    }

    void onPublishTerminated(const Header& header, Reader& reader) const {
        const auto reason = reader.get<Reason>();
        NanPublishTerminatedInd ind = {};

        if (!reason || !handlers_.EventPublishTerminated) return;

        ind.publish_id = header.handle;
        setStatus(reason->reason, &ind.reason, ind.nan_reason);
        handlers_.EventPublishTerminated(&ind);
    }

    void onSubscribeTerminated(const Header& header, Reader& reader) const {
        const auto reason = reader.get<Reason>();
        NanSubscribeTerminatedInd ind = {};

        if (!reason || !handlers_.EventSubscribeTerminated) return;

        ind.subscribe_id = header.handle;
        setStatus(reason->reason, &ind.reason, ind.nan_reason);
        handlers_.EventSubscribeTerminated(&ind);
    }

    void onMatch(const Header& header, Reader& reader) const {
        const auto params = reader.get<MatchParams>();

        if (!params || !handlers_.EventMatch) return;

        // Several kilobytes
        const auto ind = std::make_unique<NanMatchInd>();
        ind->publish_subscribe_id = header.handle;
        ind->requestor_instance_id = params->match_handle;
        ind->match_occured_flag = !!(params->flags & MATCH_IN_BEACON);
        ind->out_of_resource_flag = !!(params->flags & MATCH_OUT_OF_RESOURCE);

        reader.forEachTlv([&ind](uint16_t type, const uint8_t* value, size_t len) {
            uint32_t sdea = 0;

            switch (type) {
                case TLV_SERVICE_SPECIFIC_INFO:
                    copyArray(value, len, ind->service_specific_info,
                              &ind->service_specific_info_len);
                    break;
                case TLV_EXTENDED_SERVICE_SPECIFIC_INFO:
                    copyArray(value, len, ind->sdea_service_specific_info,
                              &ind->sdea_service_specific_info_len);
                    break;
                case TLV_SDF_MATCH_FILTER:
                    copyArray(value, len, ind->sdf_match_filter, &ind->sdf_match_filter_len);
                    break;
                case TLV_MAC_ADDRESS:
                    copyValue(value, len, &ind->addr);
                    break;
                case TLV_RSSI:
                    copyValue(value, len, &ind->rssi_value);
                    break;
                case TLV_CIPHER_SUITE:
                    copyValue(value, len, &ind->peer_cipher_type);
                    break;
                case TLV_SCID:
                    copyArray(value, len, ind->scid, &ind->scid_len);
                    break;
                case TLV_SDEA_CTRL:
                    copyValue(value, len, &sdea);
                    ind->peer_sdea_params.security_cfg = sdea & SDEA_SECURITY
                                                                 ? NAN_DP_CONFIG_SECURITY
                                                                 : NAN_DP_CONFIG_NO_SECURITY;
                    ind->peer_sdea_params.ranging_state =
                            sdea & SDEA_RANGING ? NAN_RANGING_ENABLE : NAN_RANGING_DISABLE;
                    break;
                case TLV_RANGING_RESULT:
                    // The same two fields
                    copyValue(value, len, &ind->range_info);
                    break;
                default:
                    break;
            }
        });
        handlers_.EventMatch(ind.get());
    }

    void onMatchExpired(const Header& header, Reader& reader) const {
        const auto match_handle = reader.get<uint32_t>();
        NanMatchExpiredInd ind = {};

        if (!match_handle || !handlers_.EventMatchExpired) return;

        ind.publish_subscribe_id = header.handle;
        ind.requestor_instance_id = *match_handle;
        handlers_.EventMatchExpired(&ind);
    }

    void onDiscoveryEngine(Reader& reader) const {
        if (!handlers_.EventDiscEngEvent) return;

        reader.forEachTlv([this](uint16_t type, const uint8_t* value, size_t len) {
            NanDiscEngEventInd ind = {};

            switch (type) {
                case TLV_EVENT_MAC_ADDRESS:
                    ind.event_type = NAN_EVENT_ID_DISC_MAC_ADDR;
                    copyValue(value, len, &ind.data.mac_addr.addr);
                    break;
                case TLV_EVENT_STARTED_CLUSTER:
                    ind.event_type = NAN_EVENT_ID_STARTED_CLUSTER;
                    copyValue(value, len, &ind.data.cluster.addr);
                    break;
                case TLV_EVENT_JOINED_CLUSTER:
                    ind.event_type = NAN_EVENT_ID_JOINED_CLUSTER;
                    copyValue(value, len, &ind.data.cluster.addr);
                    break;
                default:
                    return;
            }
            handlers_.EventDiscEngEvent(&ind);
        });
    }

    void onFollowup(const Header& header, Reader& reader) const {
        const auto params = reader.get<ReceivedFollowupParams>();

        if (!params || !handlers_.EventFollowup) return;

        const auto ind = std::make_unique<NanFollowupInd>();
        ind->publish_subscribe_id = header.handle;
        ind->requestor_instance_id = params->match_handle;
        ind->dw_or_faw = params->flags & 1;

        reader.forEachTlv([&ind](uint16_t type, const uint8_t* value, size_t len) {
            switch (type) {
                case TLV_SERVICE_SPECIFIC_INFO:
                    copyArray(value, len, ind->service_specific_info,
                              &ind->service_specific_info_len);
                    break;
                case TLV_EXTENDED_SERVICE_SPECIFIC_INFO:
                    copyArray(value, len, ind->sdea_service_specific_info,
                              &ind->sdea_service_specific_info_len);
                    break;
                case TLV_MAC_ADDRESS:
                    copyValue(value, len, &ind->addr);
                    break;
                default:
                    break;
            }
        });
        handlers_.EventFollowup(ind.get());
    }

    void onFollowupSent(const Header& header, Reader& reader) const {
        const auto reason = reader.get<uint32_t>();
        NanTransmitFollowupInd ind = {};

        if (!reason || !handlers_.EventTransmitFollowup) return;

        ind.id = header.transaction_id;
        setStatus(*reason, &ind.reason, ind.nan_reason);
        handlers_.EventTransmitFollowup(&ind);
    }

    void onDisabled(Reader& reader) const {
        const auto reason = reader.get<Reason>();
        NanDisabledInd ind = {};

        if (!reason || !handlers_.EventDisabled) return;

        setStatus(reason->reason, &ind.reason, ind.nan_reason);
        ALOGI("Wi-Fi Aware: disabled: %s", ind.nan_reason);
        handlers_.EventDisabled(&ind);
    }

    const NanCallbackHandler handlers_;
};

/*
 * The socket that all requests go out on, since the driver gives NAN to a
 * single one, and that all of the firmware's messages come in on. A request
 * reads the kernel's answer, and so may read messages from the firmware, too:
 * those are left to the thread that waits for them, as the HAL calls with a
 * lock that the callbacks also take.
 */
class Connection {
  public:
    explicit Connection(const NanCallbackHandler& handlers)
        : dispatcher_(handlers),
          sock_(nl_socket_alloc(), nl_socket_free),
          wake_fd_(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {}
    ~Connection() {
        if (wake_fd_ >= 0) close(wake_fd_);
    }

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    bool open() {
        if (!sock_ || wake_fd_ < 0 || genl_connect(sock_.get())) return false;

        // The firmware's messages carry no sequence number of ours
        nl_socket_disable_seq_check(sock_.get());
        return !nl_socket_modify_cb(
                sock_.get(), NL_CB_VALID, NL_CB_CUSTOM,
                [](nl_msg* msg, void* arg) -> int {
                    static_cast<Connection*>(arg)->onEvent(msg);
                    return NL_OK;
                },
                this);
    }

    int send(unsigned int ifindex, const std::vector<uint8_t>& message) {
        std::lock_guard<std::mutex> lock(lock_);

        const int err = nl80211Request(
                sock_.get(), NL80211_CMD_VENDOR, 0,
                [&](nl_msg* msg) {
                    if (nla_put_u32(msg, NL80211_ATTR_IFINDEX, ifindex) < 0 ||
                        nla_put_u32(msg, NL80211_ATTR_VENDOR_ID, kVendorIdQca) < 0 ||
                        nla_put_u32(msg, NL80211_ATTR_VENDOR_SUBCMD, kSubcmdNan) < 0)
                        return -1;

                    nlattr* data = nla_nest_start(msg, NL80211_ATTR_VENDOR_DATA | NLA_F_NESTED);
                    if (!data || nla_put(msg, kAttrCmdData, message.size(), message.data()) < 0)
                        return -1;
                    return nla_nest_end(msg, data);
                },
                nullptr, nullptr);
        if (!messages_.empty()) wake();
        return err;
    }

    void run() {
        pollfd pfds[] = {
                {.fd = nl_socket_get_fd(sock_.get()), .events = POLLIN, .revents = 0},
                {.fd = wake_fd_, .events = POLLIN, .revents = 0},
        };

        while (true) {
            std::vector<std::vector<uint8_t>> messages;

            if (poll(pfds, std::size(pfds), -1) < 0) {
                if (errno == EINTR) continue;
                ALOGE("Wi-Fi Aware: %s", strerror(errno));
                return;
            }

            {
                std::lock_guard<std::mutex> lock(lock_);
                uint64_t count;

                if (stopped_) return;
                if (pfds[1].revents) (void)!read(wake_fd_, &count, sizeof(count));

                // A request may have read what there was
                if (poll(pfds, 1, 0) > 0) {
                    const int err = nl_recvmsgs_default(sock_.get());
                    // Some messages were lost, but the next ones will come
                    if (err < 0) ALOGE("Wi-Fi Aware: %s", nl_geterror(err));
                }
                messages.swap(messages_);
            }

            for (const auto& message : messages) dispatcher_.dispatch(message);
        }
    }

    // Doesn't wait for the thread, which may be in a callback. The socket has to
    // go at once, though, for the driver to give NAN to the next one.
    void stop() {
        std::lock_guard<std::mutex> lock(lock_);

        stopped_ = true;
        nl_close(sock_.get());
        wake();
    }

  private:
    void wake() {
        const uint64_t one = 1;

        if (write(wake_fd_, &one, sizeof(one)) != sizeof(one))
            ALOGE("Wi-Fi Aware: cannot wake: %s", strerror(errno));
    }

    void onEvent(nl_msg* msg) {
        auto* gnlh = static_cast<genlmsghdr*>(nlmsg_data(nlmsg_hdr(msg)));
        nlattr* tb[NL80211_ATTR_MAX + 1];
        nlattr* data[kAttrCmdData + 1];

        if (gnlh->cmd != NL80211_CMD_VENDOR ||
            nla_parse(tb, NL80211_ATTR_MAX, genlmsg_attrdata(gnlh, 0), genlmsg_attrlen(gnlh, 0),
                      nullptr) ||
            !tb[NL80211_ATTR_VENDOR_ID] ||
            nla_get_u32(tb[NL80211_ATTR_VENDOR_ID]) != kVendorIdQca ||
            !tb[NL80211_ATTR_VENDOR_SUBCMD] ||
            nla_get_u32(tb[NL80211_ATTR_VENDOR_SUBCMD]) != kSubcmdNan ||
            !tb[NL80211_ATTR_VENDOR_DATA] ||
            nla_parse_nested(data, kAttrCmdData, tb[NL80211_ATTR_VENDOR_DATA], nullptr) ||
            !data[kAttrCmdData])
            return;

        const auto* bytes = static_cast<const uint8_t*>(nla_data(data[kAttrCmdData]));
        messages_.emplace_back(bytes, bytes + nla_len(data[kAttrCmdData]));
    }

    const Dispatcher dispatcher_;
    const std::unique_ptr<nl_sock, decltype(&nl_socket_free)> sock_;
    const int wake_fd_;
    std::mutex lock_;  // of what follows, and of reading the socket
    std::vector<std::vector<uint8_t>> messages_;
    bool stopped_ = false;
};

std::mutex gLock;
std::shared_ptr<Connection> gConnection;

wifi_error send(wifi_interface_handle iface, Request& request) {
    if (!iface) return WIFI_ERROR_INVALID_ARGS;

    const unsigned int ifindex = if_nametoindex(iface->name.c_str());
    if (!ifindex) return WIFI_ERROR_NOT_AVAILABLE;

    std::shared_ptr<Connection> connection;
    {
        std::lock_guard<std::mutex> lock(gLock);
        connection = gConnection;
    }
    if (!connection) return WIFI_ERROR_UNINITIALIZED;

    const int err = connection->send(ifindex, request.finish());
    if (err < 0) ALOGE("Wi-Fi Aware: cannot send a request: %s", strerror(-err));
    return errnoToWifiError(err);
}

// The parameters that a request to enable and one to configure have in common.
// The firmware keeps its defaults for those that aren't there.
template <typename T>
void addConfig(const T& config, Request* request) {
    if (config.config_rssi_window_size) request->tlv(TLV_RSSI_WINDOW, config.rssi_window_size_val);
    if (config.config_5g_rssi_close_proximity)
        request->tlv(TLV_5G_RSSI_PROXIMITY, config.rssi_close_proximity_5g_val);
    if (config.config_cluster_attribute_val)
        request->tlv(TLV_CLUSTER_ATTRIBUTE_IN_SDF, config.config_cluster_attribute_val);
    if (config.config_scan_params) {
        // In the order of NanChannelIndex
        constexpr uint32_t kSocialChannels[NAN_MAX_SOCIAL_CHANNELS] = {6, 44, 149};

        for (int i = 0; i < NAN_MAX_SOCIAL_CHANNELS; i++)
            request->tlv<uint32_t>(TLV_SOCIAL_CHANNEL_SCAN,
                                   uint32_t{config.scan_params_val.scan_period[i]} << 16 |
                                           uint32_t{config.scan_params_val.dwell_time[i]} << 8 |
                                           kSocialChannels[i]);
    }
    if (config.config_random_factor_force)
        request->tlv(TLV_RANDOM_FACTOR_FORCE, config.random_factor_force_val);
    if (config.config_hop_count_force)
        request->tlv(TLV_HOP_COUNT_FORCE, config.hop_count_force_val);
    if (config.config_dw.config_2dot4g_dw_band)
        request->tlv(TLV_2G_COMMITTED_DW, config.config_dw.dw_2dot4g_interval_val);
    if (config.config_dw.config_5g_dw_band)
        request->tlv(TLV_5G_COMMITTED_DW, config.config_dw.dw_5g_interval_val);
    if (config.config_disc_mac_addr_randomization)
        request->tlv(TLV_MAC_RANDOM_INTERVAL, config.disc_mac_addr_rand_interval_sec);
    if (config.config_subscribe_sid_beacon)
        request->tlv(TLV_SUBSCRIBE_SID_BEACON, config.subscribe_sid_beacon_val);
    if (config.config_discovery_beacon_int)
        request->tlv(TLV_BEACON_INTERVAL, config.discovery_beacon_interval);
    request->tlv<uint32_t>(TLV_DISCOVERY_INDICATIONS, config.discovery_indication_cfg);
    if (config.config_nss) request->tlv(TLV_CHAINS, config.nss);
    if (config.config_enable_ranging) request->tlv(TLV_DEVICE_RANGING, config.enable_ranging);
    if (config.config_dw_early_termination)
        request->tlv(TLV_DW_EARLY_TERMINATION, config.enable_dw_termination);
}

// What a session's requests have in common, before and after what they don't
template <typename T>
void addService(const T& msg, Request* request) {
    request->optionalTlv(TLV_SERVICE_NAME, msg.service_name, msg.service_name_len);
    request->optionalTlv(TLV_SERVICE_SPECIFIC_INFO, msg.service_specific_info,
                         msg.service_specific_info_len);
    request->optionalTlv(TLV_RX_MATCH_FILTER, msg.rx_match_filter, msg.rx_match_filter_len);
    request->optionalTlv(TLV_TX_MATCH_FILTER, msg.tx_match_filter, msg.tx_match_filter_len);
}

template <typename T>
void addSecurityAndRanging(const T& msg, Request* request) {
    const NanSdeaCtrlParams& params = msg.sdea_params;
    const NanRangingCfg& ranging = msg.ranging_cfg;
    uint32_t sdea = 0;

    if (msg.cipher_type) request->tlv(TLV_CIPHER_SUITE, msg.cipher_type);
    if (msg.key_info.key_type == NAN_SECURITY_KEY_INPUT_PMK)
        request->tlv(TLV_PMK, msg.key_info.body.pmk_info.pmk, NAN_PMK_INFO_LEN);
    if (msg.key_info.key_type == NAN_SECURITY_KEY_INPUT_PASSPHRASE)
        request->optionalTlv(TLV_PASSPHRASE, msg.key_info.body.passphrase_info.passphrase,
                             msg.key_info.body.passphrase_info.passphrase_len);

    if (params.config_nan_data_path) {
        sdea |= SDEA_DATA_PATH;
        if (params.ndp_type == NAN_DATA_PATH_MULTICAST_MSG) sdea |= SDEA_DATA_PATH_MULTICAST;
    }
    if (params.qos_cfg) sdea |= SDEA_QOS;
    if (params.security_cfg == NAN_DP_CONFIG_SECURITY) sdea |= SDEA_SECURITY;
    if (params.ranging_state == NAN_RANGING_ENABLE) sdea |= SDEA_RANGING;
    if (params.range_report == NAN_ENABLE_RANGE_REPORT) sdea |= SDEA_RANGE_REPORT;
    request->tlv(TLV_SDEA_CTRL, sdea);

    if (ranging.ranging_interval_msec || ranging.config_ranging_indications) {
        const uint32_t indications = ranging.config_ranging_indications;

        request->tlv(TLV_RANGING_CONFIG,
                     RangingConfig{
                             .resolution = 0,
                             .interval_ms = ranging.ranging_interval_msec,
                             .indications = indications,
                             .ingress_mm = indications & NAN_RANGING_INDICATE_INGRESS_MET_MASK
                                                   ? ranging.distance_ingress_mm
                                                   : 0,
                             .egress_mm = indications & NAN_RANGING_INDICATE_EGRESS_MET_MASK
                                                  ? ranging.distance_egress_mm
                                                  : 0,
                     });
    }

    request->optionalTlv(TLV_EXTENDED_SERVICE_SPECIFIC_INFO, msg.sdea_service_specific_info,
                         msg.sdea_service_specific_info_len);
}

// The passphrase and key are bounded by the HAL, this only makes sure of it
template <typename T>
bool isValid(const T& msg) {
    return msg.service_name_len <= sizeof(msg.service_name) &&
           msg.service_specific_info_len <= sizeof(msg.service_specific_info) &&
           msg.rx_match_filter_len <= sizeof(msg.rx_match_filter) &&
           msg.tx_match_filter_len <= sizeof(msg.tx_match_filter) &&
           msg.sdea_service_specific_info_len <= sizeof(msg.sdea_service_specific_info) &&
           (msg.key_info.key_type != NAN_SECURITY_KEY_INPUT_PASSPHRASE ||
            msg.key_info.body.passphrase_info.passphrase_len <= NAN_SECURITY_MAX_PASSPHRASE_LEN);
}

}  // namespace

bool isNanVendorCommand(const nl80211_vendor_cmd_info& info) {
    return info.vendor_id == kVendorIdQca && info.subcmd == kSubcmdNan;
}

wifi_error halNanRegisterHandler(wifi_interface_handle iface, NanCallbackHandler handlers) {
    if (!iface) return WIFI_ERROR_INVALID_ARGS;

    auto connection = std::make_shared<Connection>(handlers);
    if (!connection->open()) return WIFI_ERROR_UNKNOWN;

    stopNan();

    std::lock_guard<std::mutex> lock(gLock);
    gConnection = connection;
    std::thread([connection] { connection->run(); }).detach();
    return WIFI_SUCCESS;
}

wifi_error halNanGetCapabilities(transaction_id id, wifi_interface_handle iface) {
    Request request(MSG_CAPABILITIES_REQ, id);

    return send(iface, request);
}

wifi_error halNanEnable(transaction_id id, wifi_interface_handle iface, NanEnableRequest* msg) {
    if (!msg) return WIFI_ERROR_INVALID_ARGS;

    Request request(MSG_ENABLE_REQ, id);
    request.tlv(TLV_CLUSTER_ID_LOW, msg->cluster_low);
    request.tlv(TLV_CLUSTER_ID_HIGH, msg->cluster_high);
    request.tlv(TLV_MASTER_PREFERENCE, msg->master_pref);
    if (msg->config_support_5g) request.tlv(TLV_5G_SUPPORT, msg->support_5g_val);
    if (msg->config_sid_beacon) request.tlv(TLV_SID_BEACON, msg->sid_beacon_val);
    if (msg->config_2dot4g_rssi_close) request.tlv(TLV_2G_RSSI_CLOSE, msg->rssi_close_2dot4g_val);
    if (msg->config_2dot4g_rssi_middle)
        request.tlv(TLV_2G_RSSI_MIDDLE, msg->rssi_middle_2dot4g_val);
    if (msg->config_hop_count_limit) request.tlv(TLV_HOP_COUNT_LIMIT, msg->hop_count_limit_val);
    if (msg->config_2dot4g_support) request.tlv(TLV_2G_SUPPORT, msg->support_2dot4g_val);
    if (msg->config_2dot4g_beacons) request.tlv(TLV_2G_BEACON, msg->beacon_2dot4g_val);
    if (msg->config_2dot4g_sdf) request.tlv(TLV_2G_SDF, msg->sdf_2dot4g_val);
    if (msg->config_5g_beacons) request.tlv(TLV_5G_BEACON, msg->beacon_5g_val);
    if (msg->config_5g_sdf) request.tlv(TLV_5G_SDF, msg->sdf_5g_val);
    if (msg->config_2dot4g_rssi_proximity)
        request.tlv(TLV_2G_RSSI_PROXIMITY, msg->rssi_proximity_2dot4g_val);
    if (msg->config_5g_rssi_close) request.tlv(TLV_5G_RSSI_CLOSE, msg->rssi_close_5g_val);
    if (msg->config_5g_rssi_middle) request.tlv(TLV_5G_RSSI_MIDDLE, msg->rssi_middle_5g_val);
    if (msg->config_oui) request.tlv(TLV_OUI, msg->oui_val);
    if (msg->config_intf_addr)
        request.tlv(TLV_SOURCE_MAC, msg->intf_addr_val, sizeof(msg->intf_addr_val));
    request.tlv<uint32_t>(TLV_2G_CHANNEL,
                          msg->config_24g_channel ? msg->channel_24g_val : kDefaultFreq);
    if (msg->config_5g_channel) request.tlv<uint32_t>(TLV_5G_CHANNEL, msg->channel_5g_val);
    addConfig(*msg, &request);

    return send(iface, request);
}

wifi_error halNanDisable(transaction_id id, wifi_interface_handle iface) {
    Request request(MSG_DISABLE_REQ, id);

    return send(iface, request);
}

wifi_error halNanConfig(transaction_id id, wifi_interface_handle iface, NanConfigRequest* msg) {
    if (!msg) return WIFI_ERROR_INVALID_ARGS;

    Request request(MSG_CONFIG_REQ, id);
    if (msg->config_sid_beacon) request.tlv(TLV_SID_BEACON, msg->sid_beacon);
    if (msg->config_master_pref) request.tlv(TLV_MASTER_PREFERENCE, msg->master_pref);
    if (msg->config_rssi_proximity) request.tlv(TLV_2G_RSSI_PROXIMITY, msg->rssi_proximity);
    addConfig(*msg, &request);

    return send(iface, request);
}

wifi_error halNanPublish(transaction_id id, wifi_interface_handle iface, NanPublishRequest* msg) {
    if (!msg || !isValid(*msg)) return WIFI_ERROR_INVALID_ARGS;

    uint32_t flags = msg->publish_type << PUBLISH_TYPE_SHIFT |
                     msg->publish_match_indicator << PUBLISH_MATCH_ALG_SHIFT |
                     msg->publish_count << PUBLISH_COUNT_SHIFT |
                     msg->connmap << PUBLISH_CONNMAP_SHIFT |
                     (msg->recv_indication_cfg & kDisableIndMask) << PUBLISH_DISABLE_IND_SHIFT;
    if (!(msg->recv_indication_cfg & kDisableRepliedInd)) flags |= PUBLISH_REPLIED_IND;
    if (msg->tx_type == NAN_TX_TYPE_UNICAST) flags |= PUBLISH_TX_UNICAST;
    if (msg->rssi_threshold_flag) flags |= PUBLISH_RSSI_THRESHOLD;

    Request request(MSG_PUBLISH_REQ, id, msg->publish_id ? msg->publish_id : kNewSession);
    request.add(SessionParams{.ttl = msg->ttl, .period = msg->period, .flags = flags});
    addService(*msg, &request);
    request.tlv<uint32_t>(TLV_ACCEPT_POLICY, msg->service_responder_policy);
    addSecurityAndRanging(*msg, &request);

    return send(iface, request);
}

wifi_error halNanPublishCancel(transaction_id id, wifi_interface_handle iface,
                               NanPublishCancelRequest* msg) {
    if (!msg) return WIFI_ERROR_INVALID_ARGS;

    Request request(MSG_PUBLISH_CANCEL_REQ, id, sessionOf(msg->publish_id));

    return send(iface, request);
}

wifi_error halNanSubscribe(transaction_id id, wifi_interface_handle iface,
                           NanSubscribeRequest* msg) {
    if (!msg || !isValid(*msg) || msg->num_intf_addr_present > NAN_MAX_SUBSCRIBE_MAX_ADDRESS)
        return WIFI_ERROR_INVALID_ARGS;

    uint32_t flags = msg->subscribe_match_indicator << SUBSCRIBE_MATCH_ALG_SHIFT |
                     msg->subscribe_count << SUBSCRIBE_COUNT_SHIFT |
                     (msg->recv_indication_cfg & kDisableIndMask) << SUBSCRIBE_DISABLE_IND_SHIFT |
                     uint32_t{msg->connmap} << SUBSCRIBE_CONNMAP_SHIFT;
    if (msg->subscribe_type == NAN_SUBSCRIBE_TYPE_ACTIVE) flags |= SUBSCRIBE_ACTIVE;
    if (msg->serviceResponseFilter == NAN_SRF_ATTR_PARTIAL_MAC_ADDR) flags |= SUBSCRIBE_SRF_MAC;
    if (msg->serviceResponseInclude == NAN_SRF_INCLUDE_RESPOND) flags |= SUBSCRIBE_SRF_INCLUDE;
    if (msg->useServiceResponseFilter == NAN_USE_SRF) flags |= SUBSCRIBE_SRF_SEND;
    if (msg->ssiRequiredForMatchIndication == NAN_SSI_REQUIRED_IN_MATCH_IND)
        flags |= SUBSCRIBE_SSI_REQUIRED;
    if (msg->rssi_threshold_flag) flags |= SUBSCRIBE_RSSI_THRESHOLD;

    Request request(MSG_SUBSCRIBE_REQ, id, msg->subscribe_id ? msg->subscribe_id : kNewSession);
    request.add(SessionParams{.ttl = msg->ttl, .period = msg->period, .flags = flags});
    addService(*msg, &request);
    for (int i = 0; i < msg->num_intf_addr_present; i++)
        request.tlv(TLV_MAC_ADDRESS, msg->intf_addr[i], sizeof(msg->intf_addr[i]));
    addSecurityAndRanging(*msg, &request);

    return send(iface, request);
}

wifi_error halNanSubscribeCancel(transaction_id id, wifi_interface_handle iface,
                                 NanSubscribeCancelRequest* msg) {
    if (!msg) return WIFI_ERROR_INVALID_ARGS;

    Request request(MSG_SUBSCRIBE_CANCEL_REQ, id, sessionOf(msg->subscribe_id));

    return send(iface, request);
}

wifi_error halNanTransmitFollowup(transaction_id id, wifi_interface_handle iface,
                                  NanTransmitFollowupRequest* msg) {
    if (!msg || msg->service_specific_info_len > sizeof(msg->service_specific_info) ||
        msg->sdea_service_specific_info_len > sizeof(msg->sdea_service_specific_info))
        return WIFI_ERROR_INVALID_ARGS;

    uint32_t flags = msg->priority == NAN_TX_PRIORITY_HIGH ? FOLLOWUP_PRIORITY_HIGH
                                                           : FOLLOWUP_PRIORITY_NORMAL;
    if (msg->dw_or_faw == NAN_TRANSMIT_IN_FAW) flags |= FOLLOWUP_FURTHER_AVAILABILITY;
    if (msg->recv_indication_cfg & 1) flags |= FOLLOWUP_DISABLE_SENT_IND;

    Request request(MSG_FOLLOWUP_REQ, id, msg->publish_subscribe_id);
    request.add(FollowupParams{.match_handle = msg->requestor_instance_id, .flags = flags});
    request.tlv(TLV_MAC_ADDRESS, msg->addr, sizeof(msg->addr));
    request.optionalTlv(TLV_SERVICE_SPECIFIC_INFO, msg->service_specific_info,
                        msg->service_specific_info_len);
    request.optionalTlv(TLV_EXTENDED_SERVICE_SPECIFIC_INFO, msg->sdea_service_specific_info,
                        msg->sdea_service_specific_info_len);

    return send(iface, request);
}

void stopNan() {
    std::lock_guard<std::mutex> lock(gLock);

    if (gConnection) gConnection->stop();
    gConnection.reset();
}
