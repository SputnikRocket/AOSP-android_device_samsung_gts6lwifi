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

#include "rtt.h"

#include <errno.h>
#include <linux/if_ether.h>
#include <linux/nl80211.h>
#include <math.h>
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

// Half the way that light makes in a picosecond
constexpr double kMmPerPs = 0.299792458 / 2;

// Of an information element with a measurement report (802.11, 9.4.2.21)
constexpr uint8_t kMeasurementReportId = 39;

// What the driver can do, from the wiphy
struct Capabilities {
    bool supported = false;
    bool asap = false;
    bool lci = false;
    bool civic = false;
    uint32_t preambles = 0;   // BIT(NL80211_PREAMBLE_*)
    uint32_t bandwidths = 0;  // BIT(NL80211_CHAN_WIDTH_*)
    uint32_t max_frames = 31;
};

// One part of a (split) wiphy dump
int capabilitiesHandler(nl_msg* msg, void* arg) {
    auto* caps = static_cast<Capabilities*>(arg);
    auto* gnlh = static_cast<genlmsghdr*>(nlmsg_data(nlmsg_hdr(msg)));
    nlattr* tb[NL80211_ATTR_MAX + 1];
    nlattr* pmsr[NL80211_PMSR_ATTR_MAX + 1];
    nlattr* types[NL80211_PMSR_TYPE_MAX + 1];
    nlattr* ftm[NL80211_PMSR_FTM_CAPA_ATTR_MAX + 1];

    if (nla_parse(tb, NL80211_ATTR_MAX, genlmsg_attrdata(gnlh, 0), genlmsg_attrlen(gnlh, 0),
                  nullptr) ||
        !tb[NL80211_ATTR_PEER_MEASUREMENTS] ||
        nla_parse_nested(pmsr, NL80211_PMSR_ATTR_MAX, tb[NL80211_ATTR_PEER_MEASUREMENTS],
                         nullptr) ||
        !pmsr[NL80211_PMSR_ATTR_TYPE_CAPA] ||
        nla_parse_nested(types, NL80211_PMSR_TYPE_MAX, pmsr[NL80211_PMSR_ATTR_TYPE_CAPA],
                         nullptr) ||
        !types[NL80211_PMSR_TYPE_FTM] ||
        nla_parse_nested(ftm, NL80211_PMSR_FTM_CAPA_ATTR_MAX, types[NL80211_PMSR_TYPE_FTM],
                         nullptr))
        return NL_SKIP;

    caps->supported = true;
    caps->asap = ftm[NL80211_PMSR_FTM_CAPA_ATTR_ASAP];
    caps->lci = ftm[NL80211_PMSR_FTM_CAPA_ATTR_REQ_LCI];
    caps->civic = ftm[NL80211_PMSR_FTM_CAPA_ATTR_REQ_CIVICLOC];
    if (ftm[NL80211_PMSR_FTM_CAPA_ATTR_PREAMBLES])
        caps->preambles = nla_get_u32(ftm[NL80211_PMSR_FTM_CAPA_ATTR_PREAMBLES]);
    if (ftm[NL80211_PMSR_FTM_CAPA_ATTR_BANDWIDTHS])
        caps->bandwidths = nla_get_u32(ftm[NL80211_PMSR_FTM_CAPA_ATTR_BANDWIDTHS]);
    if (ftm[NL80211_PMSR_FTM_CAPA_ATTR_MAX_FTMS_PER_BURST])
        caps->max_frames = nla_get_u32(ftm[NL80211_PMSR_FTM_CAPA_ATTR_MAX_FTMS_PER_BURST]);

    return NL_SKIP;
}

wifi_error getCapabilities(unsigned int ifindex, Capabilities* caps) {
    const int err = nl80211Request(
            NL80211_CMD_GET_WIPHY, NLM_F_DUMP,
            [ifindex](nl_msg* msg) {
                if (nla_put_u32(msg, NL80211_ATTR_IFINDEX, ifindex) < 0) return -1;
                return nla_put_flag(msg, NL80211_ATTR_SPLIT_WIPHY_DUMP);
            },
            capabilitiesHandler, caps);
    if (err < 0) return errnoToWifiError(err);

    return caps->supported ? WIFI_SUCCESS : WIFI_ERROR_NOT_SUPPORTED;
}

// A peer to measure, in nl80211's terms
struct Peer {
    wifi_rtt_config config;
    nl80211_preamble preamble;
    nl80211_chan_width width;
    uint32_t center_freq;
};

/*
 * Android may have narrowed the bandwidth to what the driver can do, with the
 * channel still the peer's: find the narrower channel around the primary one.
 * Those on 5 GHz have fixed places, but 40 MHz on 2.4 GHz go either way.
 */
bool fillChannel(Peer* peer) {
    const uint32_t freq = peer->config.channel.center_freq;
    uint32_t mhz;

    switch (peer->config.bw) {
        case WIFI_RTT_BW_20:
            peer->width = peer->preamble == NL80211_PREAMBLE_LEGACY ? NL80211_CHAN_WIDTH_20_NOHT
                                                                    : NL80211_CHAN_WIDTH_20;
            peer->center_freq = freq;
            return true;
        case WIFI_RTT_BW_40:
            peer->width = NL80211_CHAN_WIDTH_40;
            mhz = 40;
            break;
        case WIFI_RTT_BW_80:
            peer->width = NL80211_CHAN_WIDTH_80;
            mhz = 80;
            break;
        default:
            return false;
    }

    if (freq < 5000) {
        peer->center_freq = peer->config.channel.center_freq0;
        return mhz == 40;
    }

    // The lower edges of channels 36 and 149, from which they are counted
    const uint32_t start = freq < 5735 ? 5170 : 5735;
    if (freq < start) return false;
    peer->center_freq = start + (freq - start) / mhz * mhz + mhz / 2;
    return true;
}

std::optional<Peer> toPeer(const wifi_rtt_config& config) {
    Peer peer = {};

    if (config.type != RTT_TYPE_2_SIDED_11MC) return std::nullopt;
    peer.config = config;

    switch (config.preamble) {
        case WIFI_RTT_PREAMBLE_LEGACY:
            peer.preamble = NL80211_PREAMBLE_LEGACY;
            break;
        case WIFI_RTT_PREAMBLE_HT:
            peer.preamble = NL80211_PREAMBLE_HT;
            break;
        case WIFI_RTT_PREAMBLE_VHT:
            peer.preamble = NL80211_PREAMBLE_VHT;
            break;
        default:
            return std::nullopt;
    }

    if (!fillChannel(&peer)) return std::nullopt;
    return peer;
}

int putFlag(nl_msg* msg, int attr, bool set) {
    return set ? nla_put_flag(msg, attr) : 0;
}

int putChannel(nl_msg* msg, const Peer& peer) {
    nlattr* channel = nla_nest_start(msg, NL80211_PMSR_PEER_ATTR_CHAN);

    if (!channel ||
        nla_put_u32(msg, NL80211_ATTR_WIPHY_FREQ, peer.config.channel.center_freq) < 0 ||
        nla_put_u32(msg, NL80211_ATTR_CHANNEL_WIDTH, peer.width) < 0 ||
        nla_put_u32(msg, NL80211_ATTR_CENTER_FREQ1, peer.center_freq) < 0)
        return -1;
    return nla_nest_end(msg, channel);
}

int putMeasurement(nl_msg* msg, const Peer& peer, const Capabilities& caps) {
    const wifi_rtt_config& config = peer.config;
    const uint32_t frames = std::min(config.num_frames_per_burst, caps.max_frames);
    nlattr* req = nla_nest_start(msg, NL80211_PMSR_PEER_ATTR_REQ);
    if (!req) return -1;
    nlattr* data = nla_nest_start(msg, NL80211_PMSR_REQ_ATTR_DATA);
    if (!data) return -1;
    nlattr* ftm = nla_nest_start(msg, NL80211_PMSR_TYPE_FTM);

    if (!ftm || putFlag(msg, NL80211_PMSR_FTM_REQ_ATTR_ASAP, caps.asap) < 0 ||
        nla_put_u32(msg, NL80211_PMSR_FTM_REQ_ATTR_PREAMBLE, peer.preamble) < 0 ||
        nla_put_u8(msg, NL80211_PMSR_FTM_REQ_ATTR_NUM_BURSTS_EXP, config.num_burst) < 0 ||
        nla_put_u16(msg, NL80211_PMSR_FTM_REQ_ATTR_BURST_PERIOD, config.burst_period) < 0 ||
        nla_put_u8(msg, NL80211_PMSR_FTM_REQ_ATTR_BURST_DURATION, config.burst_duration) < 0 ||
        nla_put_u8(msg, NL80211_PMSR_FTM_REQ_ATTR_FTMS_PER_BURST, frames) < 0 ||
        nla_put_u8(msg, NL80211_PMSR_FTM_REQ_ATTR_NUM_FTMR_RETRIES, config.num_retries_per_ftmr) <
                0 ||
        putFlag(msg, NL80211_PMSR_FTM_REQ_ATTR_REQUEST_LCI, config.LCI_request && caps.lci) < 0 ||
        putFlag(msg, NL80211_PMSR_FTM_REQ_ATTR_REQUEST_CIVICLOC,
                config.LCR_request && caps.civic) < 0)
        return -1;

    nla_nest_end(msg, ftm);
    nla_nest_end(msg, data);
    return nla_nest_end(msg, req);
}

int putPeers(nl_msg* msg, const std::vector<Peer>& peers, const Capabilities& caps) {
    nlattr* pmsr = nla_nest_start(msg, NL80211_ATTR_PEER_MEASUREMENTS);
    if (!pmsr) return -1;
    nlattr* list = nla_nest_start(msg, NL80211_PMSR_ATTR_PEERS);
    if (!list) return -1;

    for (size_t i = 0; i < peers.size(); i++) {
        nlattr* peer = nla_nest_start(msg, i + 1);

        if (!peer ||
            nla_put(msg, NL80211_PMSR_PEER_ATTR_ADDR, ETH_ALEN, peers[i].config.addr) < 0 ||
            putChannel(msg, peers[i]) < 0 || putMeasurement(msg, peers[i], caps) < 0)
            return -1;
        nla_nest_end(msg, peer);
    }

    nla_nest_end(msg, list);
    return nla_nest_end(msg, pmsr);
}

// A peer's result, with the elements that it points to
struct Result {
    wifi_rtt_result_v2 result = {};
    std::vector<uint8_t> lci;
    std::vector<uint8_t> civic;
};

uint32_t getU32(const nlattr* attr) {
    return attr ? nla_get_u32(attr) : 0;
}

uint64_t getU64(const nlattr* attr) {
    return attr ? nla_get_u64(attr) : 0;
}

// The kernel gives the contents of a measurement report's element
wifi_information_element* toElement(nlattr* attr, std::vector<uint8_t>* buffer) {
    if (!attr || nla_len(attr) > UINT8_MAX) return nullptr;

    const auto* data = static_cast<const uint8_t*>(nla_data(attr));
    *buffer = {kMeasurementReportId, static_cast<uint8_t>(nla_len(attr))};
    buffer->insert(buffer->end(), data, data + nla_len(attr));
    return reinterpret_cast<wifi_information_element*>(buffer->data());
}

wifi_rtt_status failureStatus(uint32_t reason) {
    switch (reason) {
        case NL80211_PMSR_FTM_FAILURE_NO_RESPONSE:
            return RTT_STATUS_FAIL_NO_RSP;
        case NL80211_PMSR_FTM_FAILURE_REJECTED:
            return RTT_STATUS_FAIL_REJECTED;
        case NL80211_PMSR_FTM_FAILURE_WRONG_CHANNEL:
            return RTT_STATUS_FAIL_AP_ON_DIFF_CHANNEL;
        case NL80211_PMSR_FTM_FAILURE_PEER_NOT_CAPABLE:
            return RTT_STATUS_FAIL_NO_CAPABILITY;
        case NL80211_PMSR_FTM_FAILURE_INVALID_TIMESTAMP:
            return RTT_STATUS_FAIL_INVALID_TS;
        case NL80211_PMSR_FTM_FAILURE_PEER_BUSY:
            return RTT_STATUS_FAIL_BUSY_TRY_LATER;
        case NL80211_PMSR_FTM_FAILURE_BAD_CHANGED_PARAMS:
            return RTT_STATUS_FAIL_FTM_PARAM_OVERRIDE;
        default:
            return RTT_STATUS_FAILURE;
    }
}

wifi_rtt_status toStatus(uint32_t status, const nlattr* reason) {
    switch (status) {
        case NL80211_PMSR_STATUS_SUCCESS:
            return RTT_STATUS_SUCCESS;
        case NL80211_PMSR_STATUS_REFUSED:
            return RTT_STATUS_FAIL_SCHEDULE;
        case NL80211_PMSR_STATUS_TIMEOUT:
            return RTT_STATUS_FAIL_TM_TIMEOUT;
        default:
            return failureStatus(getU32(reason));
    }
}

wifi_rate toRate(nlattr* attr) {
    nlattr* tb[NL80211_RATE_INFO_MAX + 1];
    wifi_rate rate = {};

    if (attr && !nla_parse_nested(tb, NL80211_RATE_INFO_MAX, attr, nullptr))
        rate.bitrate = getU32(tb[NL80211_RATE_INFO_BITRATE32]);
    return rate;
}

void fillResult(nlattr* const ftm[], Result* out) {
    wifi_rtt_result& result = out->result.rtt_result;

    result.measurement_number = getU32(ftm[NL80211_PMSR_FTM_RESP_ATTR_NUM_FTMR_ATTEMPTS]);
    result.success_number = getU32(ftm[NL80211_PMSR_FTM_RESP_ATTR_NUM_FTMR_SUCCESSES]);
    if (ftm[NL80211_PMSR_FTM_RESP_ATTR_FTMS_PER_BURST])
        result.number_per_burst_peer = nla_get_u8(ftm[NL80211_PMSR_FTM_RESP_ATTR_FTMS_PER_BURST]);
    if (ftm[NL80211_PMSR_FTM_RESP_ATTR_NUM_BURSTS_EXP])
        result.negotiated_burst_num = nla_get_u8(ftm[NL80211_PMSR_FTM_RESP_ATTR_NUM_BURSTS_EXP]);

    // Steps of 0.5 dB below 0 dBm
    if (ftm[NL80211_PMSR_FTM_RESP_ATTR_RSSI_AVG])
        result.rssi = std::clamp(nla_get_s32(ftm[NL80211_PMSR_FTM_RESP_ATTR_RSSI_AVG]) * -2, 0,
                                 INT8_MAX);
    if (ftm[NL80211_PMSR_FTM_RESP_ATTR_RSSI_SPREAD])
        result.rssi_spread = std::clamp(
                nla_get_s32(ftm[NL80211_PMSR_FTM_RESP_ATTR_RSSI_SPREAD]) * 2, 0, INT8_MAX);
    result.tx_rate = toRate(ftm[NL80211_PMSR_FTM_RESP_ATTR_TX_RATE]);
    result.rx_rate = toRate(ftm[NL80211_PMSR_FTM_RESP_ATTR_RX_RATE]);

    result.rtt = static_cast<int64_t>(getU64(ftm[NL80211_PMSR_FTM_RESP_ATTR_RTT_AVG]));
    result.rtt_sd = llround(sqrt(getU64(ftm[NL80211_PMSR_FTM_RESP_ATTR_RTT_VARIANCE])));
    result.rtt_spread = getU64(ftm[NL80211_PMSR_FTM_RESP_ATTR_RTT_SPREAD]);
    result.distance_mm = lround(result.rtt * kMmPerPs);
    result.distance_sd_mm = lround(result.rtt_sd * kMmPerPs);
    result.distance_spread_mm = lround(result.rtt_spread * kMmPerPs);

    result.LCI = toElement(ftm[NL80211_PMSR_FTM_RESP_ATTR_LCI], &out->lci);
    result.LCR = toElement(ftm[NL80211_PMSR_FTM_RESP_ATTR_CIVICLOC], &out->civic);
}

/*
 * A request, with a socket of its own: the kernel sends the results only to
 * the one that asked, and drops the request when that is closed.
 */
class RangeRequest {
  public:
    RangeRequest(wifi_request_id id, std::vector<Peer> peers, wifi_rtt_event_handler handler)
        : id_(id),
          peers_(std::move(peers)),
          handler_(handler),
          sock_(nl_socket_alloc(), nl_socket_free),
          stop_fd_(eventfd(0, EFD_CLOEXEC)) {}
    ~RangeRequest() {
        if (stop_fd_ >= 0) close(stop_fd_);
    }

    RangeRequest(const RangeRequest&) = delete;
    RangeRequest& operator=(const RangeRequest&) = delete;

    wifi_request_id id() const { return id_; }

    wifi_error send(unsigned int ifindex, const Capabilities& caps) {
        if (!sock_ || stop_fd_ < 0 || genl_connect(sock_.get())) return WIFI_ERROR_UNKNOWN;

        // Events carry no sequence number of ours, and the first may even
        // come before the kernel's answer
        nl_socket_disable_seq_check(sock_.get());
        nl_socket_modify_cb(
                sock_.get(), NL_CB_VALID, NL_CB_CUSTOM,
                [](nl_msg* msg, void* arg) -> int {
                    static_cast<RangeRequest*>(arg)->onEvent(msg);
                    return NL_OK;
                },
                this);

        const int err = nl80211Request(
                sock_.get(), NL80211_CMD_PEER_MEASUREMENT_START, 0,
                [&](nl_msg* msg) {
                    if (nla_put_u32(msg, NL80211_ATTR_IFINDEX, ifindex) < 0) return -1;
                    return putPeers(msg, peers_, caps);
                },
                nullptr, nullptr);
        if (err < 0) ALOGE("Distance measuring: cannot start: %s", strerror(-err));
        return errnoToWifiError(err);
    }

    // Returns whether all results have come, or false if stopped
    bool wait() {
        pollfd pfds[] = {
                {.fd = stop_fd_, .events = POLLIN, .revents = 0},
                {.fd = nl_socket_get_fd(sock_.get()), .events = POLLIN, .revents = 0},
        };

        while (!complete_) {
            if (poll(pfds, std::size(pfds), -1) < 0) {
                if (errno == EINTR) continue;
                ALOGE("Distance measuring: %s", strerror(errno));
                break;
            }
            if (pfds[0].revents) return false;

            const int err = nl_recvmsgs_default(sock_.get());
            if (err < 0) {
                ALOGE("Distance measuring: %s", nl_geterror(err));
                break;
            }
        }
        return true;
    }

    void stop() {
        const uint64_t stop = 1;

        if (write(stop_fd_, &stop, sizeof(stop)) != sizeof(stop))
            ALOGE("Distance measuring: cannot stop: %s", strerror(errno));
    }

    // What the peers without a result get is up to Android
    void report() {
        std::vector<wifi_rtt_result_v2*> results;

        for (const auto& result : results_) results.push_back(&result->result);
        handler_.on_rtt_results_v2(id_, results.size(), results.data());
    }

  private:
    void onEvent(nl_msg* msg) {
        auto* gnlh = static_cast<genlmsghdr*>(nlmsg_data(nlmsg_hdr(msg)));
        nlattr* tb[NL80211_ATTR_MAX + 1];
        nlattr* pmsr[NL80211_PMSR_ATTR_MAX + 1];
        nlattr* peer;
        int rem;

        if (gnlh->cmd == NL80211_CMD_PEER_MEASUREMENT_COMPLETE) {
            complete_ = true;
            return;
        }

        if (gnlh->cmd != NL80211_CMD_PEER_MEASUREMENT_RESULT ||
            nla_parse(tb, NL80211_ATTR_MAX, genlmsg_attrdata(gnlh, 0), genlmsg_attrlen(gnlh, 0),
                      nullptr) ||
            !tb[NL80211_ATTR_PEER_MEASUREMENTS] ||
            nla_parse_nested(pmsr, NL80211_PMSR_ATTR_MAX, tb[NL80211_ATTR_PEER_MEASUREMENTS],
                             nullptr) ||
            !pmsr[NL80211_PMSR_ATTR_PEERS])
            return;

        nla_for_each_nested(peer, pmsr[NL80211_PMSR_ATTR_PEERS], rem) onPeer(peer);
    }

    void onPeer(nlattr* attr) {
        nlattr* tb[NL80211_PMSR_PEER_ATTR_MAX + 1];
        nlattr* resp[NL80211_PMSR_RESP_ATTR_MAX + 1];
        nlattr* types[NL80211_PMSR_TYPE_MAX + 1];
        nlattr* ftm[NL80211_PMSR_FTM_RESP_ATTR_MAX + 1];

        if (nla_parse_nested(tb, NL80211_PMSR_PEER_ATTR_MAX, attr, nullptr) ||
            !tb[NL80211_PMSR_PEER_ATTR_ADDR] ||
            nla_len(tb[NL80211_PMSR_PEER_ATTR_ADDR]) != ETH_ALEN ||
            !tb[NL80211_PMSR_PEER_ATTR_RESP] ||
            nla_parse_nested(resp, NL80211_PMSR_RESP_ATTR_MAX, tb[NL80211_PMSR_PEER_ATTR_RESP],
                             nullptr) ||
            !resp[NL80211_PMSR_RESP_ATTR_STATUS] || !resp[NL80211_PMSR_RESP_ATTR_DATA] ||
            nla_parse_nested(types, NL80211_PMSR_TYPE_MAX, resp[NL80211_PMSR_RESP_ATTR_DATA],
                             nullptr) ||
            !types[NL80211_PMSR_TYPE_FTM] ||
            nla_parse_nested(ftm, NL80211_PMSR_FTM_RESP_ATTR_MAX, types[NL80211_PMSR_TYPE_FTM],
                             nullptr))
            return;

        const void* addr = nla_data(tb[NL80211_PMSR_PEER_ATTR_ADDR]);
        const auto peer = std::find_if(peers_.begin(), peers_.end(), [addr](const Peer& p) {
            return !memcmp(p.config.addr, addr, ETH_ALEN);
        });
        if (peer == peers_.end()) return;

        auto out = std::make_unique<Result>();
        wifi_rtt_result& result = out->result.rtt_result;

        memcpy(result.addr, addr, ETH_ALEN);
        result.type = RTT_TYPE_2_SIDED_11MC;
        result.status = toStatus(nla_get_u32(resp[NL80211_PMSR_RESP_ATTR_STATUS]),
                                 ftm[NL80211_PMSR_FTM_RESP_ATTR_FAIL_REASON]);
        // From nanoseconds since boot to microseconds
        result.ts = getU64(resp[NL80211_PMSR_RESP_ATTR_HOST_TIME]) / 1000;
        // From seconds to steps of 128 ms
        result.retry_after_duration = std::min<uint64_t>(
                getU32(ftm[NL80211_PMSR_FTM_RESP_ATTR_BUSY_RETRY_TIME]) * 1000ULL / 128,
                UINT8_MAX);
        out->result.frequency = peer->config.channel.center_freq;
        out->result.packet_bw = peer->config.bw;
        if (result.status == RTT_STATUS_SUCCESS) fillResult(ftm, out.get());

        results_.push_back(std::move(out));
    }

    const wifi_request_id id_;
    const std::vector<Peer> peers_;
    const wifi_rtt_event_handler handler_;
    std::unique_ptr<nl_sock, decltype(&nl_socket_free)> sock_;
    const int stop_fd_;
    bool complete_ = false;
    std::vector<std::unique_ptr<Result>> results_;
};

// The HAL has one request at a time
std::mutex gLock;
std::shared_ptr<RangeRequest> gRequest;

void runRequest(const std::shared_ptr<RangeRequest>& request) {
    if (!request->wait()) return;

    {
        std::lock_guard<std::mutex> lock(gLock);
        // Cancelled just now
        if (gRequest != request) return;
        gRequest.reset();
    }

    // Without the lock: the HAL has one of its own, which it holds in calls
    request->report();
}

}  // namespace

wifi_error halGetRttCapabilities(wifi_interface_handle iface, wifi_rtt_capabilities* capabilities) {
    Capabilities caps;

    if (!iface || !capabilities) return WIFI_ERROR_INVALID_ARGS;

    const unsigned int ifindex = if_nametoindex(iface->name.c_str());
    if (!ifindex) return WIFI_ERROR_NOT_AVAILABLE;

    const wifi_error err = getCapabilities(ifindex, &caps);
    if (err != WIFI_SUCCESS) return err;

    *capabilities = {};
    capabilities->rtt_ftm_supported = 1;
    capabilities->lci_support = caps.lci;
    capabilities->lcr_support = caps.civic;
    if (caps.preambles & (1 << NL80211_PREAMBLE_LEGACY))
        capabilities->preamble_support |= PREAMBLE_LEGACY;
    if (caps.preambles & (1 << NL80211_PREAMBLE_HT)) capabilities->preamble_support |= PREAMBLE_HT;
    if (caps.preambles & (1 << NL80211_PREAMBLE_VHT))
        capabilities->preamble_support |= PREAMBLE_VHT;
    if (caps.bandwidths & (1 << NL80211_CHAN_WIDTH_20)) capabilities->bw_support |= BW_20_SUPPORT;
    if (caps.bandwidths & (1 << NL80211_CHAN_WIDTH_40)) capabilities->bw_support |= BW_40_SUPPORT;
    if (caps.bandwidths & (1 << NL80211_CHAN_WIDTH_80)) capabilities->bw_support |= BW_80_SUPPORT;

    return WIFI_SUCCESS;
}

wifi_error halRttRangeRequest(wifi_request_id id, wifi_interface_handle iface, unsigned num_configs,
                              wifi_rtt_config configs[], wifi_rtt_event_handler handler) {
    std::vector<Peer> peers;
    Capabilities caps;

    if (!iface || !num_configs || !configs || !handler.on_rtt_results_v2)
        return WIFI_ERROR_INVALID_ARGS;

    for (unsigned i = 0; i < num_configs; i++) {
        const auto peer = toPeer(configs[i]);
        if (!peer) return WIFI_ERROR_INVALID_ARGS;
        peers.push_back(*peer);
    }

    const unsigned int ifindex = if_nametoindex(iface->name.c_str());
    if (!ifindex) return WIFI_ERROR_NOT_AVAILABLE;

    std::lock_guard<std::mutex> lock(gLock);
    if (gRequest) return WIFI_ERROR_BUSY;

    wifi_error err = getCapabilities(ifindex, &caps);
    if (err != WIFI_SUCCESS) return err;

    auto request = std::make_shared<RangeRequest>(id, std::move(peers), handler);
    err = request->send(ifindex, caps);
    if (err != WIFI_SUCCESS) return err;

    gRequest = request;
    std::thread(runRequest, request).detach();
    return WIFI_SUCCESS;
}

// Of the whole request: the HAL forgets it too, whichever peers it names
wifi_error halRttRangeCancel(wifi_request_id id, wifi_interface_handle iface,
                             unsigned /*num_devices*/, mac_addr /*addrs*/[]) {
    if (!iface) return WIFI_ERROR_INVALID_ARGS;

    std::lock_guard<std::mutex> lock(gLock);
    if (!gRequest || gRequest->id() != id) return WIFI_ERROR_INVALID_REQUEST_ID;

    gRequest->stop();
    gRequest.reset();
    return WIFI_SUCCESS;
}

void stopRtt() {
    std::lock_guard<std::mutex> lock(gLock);

    if (gRequest) gRequest->stop();
    gRequest.reset();
}
