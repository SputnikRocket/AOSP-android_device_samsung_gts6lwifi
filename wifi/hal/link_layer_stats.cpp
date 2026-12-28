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

#include "link_layer_stats.h"

#include <linux/nl80211.h>
#include <net/if.h>
#include <string.h>

#include <algorithm>
#include <memory>

#include <log/log.h>
#include <netlink/attr.h>
#include <netlink/genl/genl.h>
#include <netlink/msg.h>

#include "interface.h"
#include "nl80211.h"
#include "station_info.h"

namespace {

// In milliseconds. The HAL's counters have 32 bits, and wrap.
struct RadioTimes {
    uint32_t on = 0;
    uint32_t tx = 0;
    uint32_t rx = 0;
    uint32_t scan = 0;
};

struct Survey {
    RadioTimes radio;
    uint32_t freq = 0;  // the channel in use, or 0
    uint32_t channel_on = 0;
    uint32_t channel_busy = 0;
};

uint32_t getTime(const nlattr* attr) {
    return attr ? static_cast<uint32_t>(nla_get_u64(attr)) : 0;
}

int surveyHandler(nl_msg* msg, void* arg) {
    auto* survey = static_cast<Survey*>(arg);
    auto* gnlh = static_cast<genlmsghdr*>(nlmsg_data(nlmsg_hdr(msg)));
    nlattr* tb[NL80211_ATTR_MAX + 1];
    nlattr* info[NL80211_SURVEY_INFO_MAX + 1];

    if (nla_parse(tb, NL80211_ATTR_MAX, genlmsg_attrdata(gnlh, 0), genlmsg_attrlen(gnlh, 0),
                  nullptr) ||
        !tb[NL80211_ATTR_SURVEY_INFO] ||
        nla_parse_nested(info, NL80211_SURVEY_INFO_MAX, tb[NL80211_ATTR_SURVEY_INFO], nullptr))
        return NL_SKIP;

    if (!info[NL80211_SURVEY_INFO_FREQUENCY]) {
        // The radio as a whole
        survey->radio = {
                .on = getTime(info[NL80211_SURVEY_INFO_TIME]),
                .tx = getTime(info[NL80211_SURVEY_INFO_TIME_TX]),
                .rx = getTime(info[NL80211_SURVEY_INFO_TIME_RX]),
                .scan = getTime(info[NL80211_SURVEY_INFO_TIME_SCAN]),
        };
    } else if (info[NL80211_SURVEY_INFO_IN_USE] && info[NL80211_SURVEY_INFO_TIME_RX]) {
        // Without the receive time, the times are the last scan's
        survey->freq = nla_get_u32(info[NL80211_SURVEY_INFO_FREQUENCY]);
        survey->channel_on = getTime(info[NL80211_SURVEY_INFO_TIME]);
        survey->channel_busy = getTime(info[NL80211_SURVEY_INFO_TIME_BUSY]);
    }

    return NL_SKIP;
}

// The access category of a TID, from its user priority (802.11, table 10-1)
wifi_traffic_ac tidToAc(int tid) {
    switch (tid) {
        case 1:
        case 2:
            return WIFI_AC_BK;
        case 4:
        case 5:
            return WIFI_AC_VI;
        case 6:
        case 7:
            return WIFI_AC_VO;
        default:
            return WIFI_AC_BE;
    }
}

void fillLink(const StationInfo& station, wifi_iface_stat* stat) {
    stat->info.state = WIFI_ASSOCIATED;
    std::copy(station.bssid.begin(), station.bssid.end(), stat->info.bssid);
    stat->beacon_rx = station.beacon_rx;
    stat->mgmt_rx = station.beacon_rx;
    stat->rssi_mgmt = station.beacon_signal_avg;
    stat->rssi_data = station.signal_avg;
    stat->rssi_ack = station.ack_signal_avg;

    for (int tid = 0; tid < StationInfo::kNumTids; tid++) {
        const TidStats& tidStats = station.tids[tid];
        wifi_wmm_ac_stat& ac = stat->ac[tidToAc(tid)];

        ac.rx_mpdu += tidStats.rx_msdu;
        ac.tx_mpdu += tidStats.tx_msdu;
        ac.retries += tidStats.tx_retries;
        ac.mpdu_lost += tidStats.tx_failed;
    }
}

}  // namespace

wifi_error halSetLinkStats(wifi_interface_handle iface, wifi_link_layer_params /*params*/) {
    return iface ? WIFI_SUCCESS : WIFI_ERROR_INVALID_ARGS;
}

wifi_error halGetLinkStats(wifi_request_id id, wifi_interface_handle iface,
                           wifi_stats_result_handler handler) {
    // With room for the one channel in use
    alignas(wifi_radio_stat) char buffer[sizeof(wifi_radio_stat) + sizeof(wifi_channel_stat)] = {};
    auto* radio = reinterpret_cast<wifi_radio_stat*>(buffer);
    wifi_iface_stat stat = {};
    Survey survey;

    if (!iface || !handler.on_link_stats_results) return WIFI_ERROR_INVALID_ARGS;

    const unsigned int ifindex = if_nametoindex(iface->name.c_str());
    if (!ifindex) return WIFI_ERROR_NOT_AVAILABLE;

    const int err = nl80211Request(
            NL80211_CMD_GET_SURVEY, NLM_F_DUMP,
            [ifindex](nl_msg* msg) { return nla_put_u32(msg, NL80211_ATTR_IFINDEX, ifindex); },
            surveyHandler, &survey);
    if (err < 0) {
        ALOGE("Cannot read %s's survey: %s", iface->name.c_str(), strerror(-err));
        return errnoToWifiError(err);
    }

    radio->on_time = survey.radio.on;
    radio->tx_time = survey.radio.tx;
    radio->rx_time = survey.radio.rx;
    radio->on_time_scan = survey.radio.scan;
    if (survey.freq) {
        radio->num_channels = 1;
        radio->channels[0].channel.width = WIFI_CHAN_WIDTH_20;
        radio->channels[0].channel.center_freq = survey.freq;
        radio->channels[0].channel.center_freq0 = survey.freq;
        radio->channels[0].on_time = survey.channel_on;
        radio->channels[0].cca_busy_time = survey.channel_busy;
    }

    stat.iface = iface;
    stat.info.mode = WIFI_INTERFACE_STA;
    stat.info.state = WIFI_DISCONNECTED;
    stat.info.time_slicing_duty_cycle_percent = 100;
    for (int ac = 0; ac < WIFI_AC_MAX; ac++) stat.ac[ac].ac = static_cast<wifi_traffic_ac>(ac);
    if (const auto station = getStationInfo(ifindex)) fillLink(*station, &stat);

    handler.on_link_stats_results(id, &stat, 1, radio);
    return WIFI_SUCCESS;
}

wifi_error halClearLinkStats(wifi_interface_handle iface, u32 /*stats_clear_req_mask*/,
                             u32* stats_clear_rsp_mask, u8 /*stop_req*/, u8* stop_rsp) {
    if (!iface || !stats_clear_rsp_mask || !stop_rsp) return WIFI_ERROR_INVALID_ARGS;

    *stats_clear_rsp_mask = 0;
    *stop_rsp = 0;
    return WIFI_SUCCESS;
}
