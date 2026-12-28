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

#include "station_info.h"

#include <string.h>

#include <netlink/attr.h>
#include <netlink/genl/genl.h>
#include <netlink/msg.h>

#include "nl80211.h"

namespace {

int8_t getSignal(const nlattr* attr) {
    return attr ? static_cast<int8_t>(nla_get_u8(attr)) : 0;
}

uint64_t getCounter(const nlattr* attr) {
    return attr ? nla_get_u64(attr) : 0;
}

void parseTids(nlattr* attr, StationInfo* info) {
    nlattr* tid;
    int rem;

    // The types start from 1
    nla_for_each_nested(tid, attr, rem) {
        nlattr* tb[NL80211_TID_STATS_MAX + 1];
        const int index = nla_type(tid) - 1;

        if (index < 0 || index >= StationInfo::kNumTids ||
            nla_parse_nested(tb, NL80211_TID_STATS_MAX, tid, nullptr))
            continue;

        info->tids[index] = {
                .rx_msdu = getCounter(tb[NL80211_TID_STATS_RX_MSDU]),
                .tx_msdu = getCounter(tb[NL80211_TID_STATS_TX_MSDU]),
                .tx_retries = getCounter(tb[NL80211_TID_STATS_TX_MSDU_RETRIES]),
                .tx_failed = getCounter(tb[NL80211_TID_STATS_TX_MSDU_FAILED]),
        };
    }
}

int stationHandler(nl_msg* msg, void* arg) {
    auto* result = static_cast<std::optional<StationInfo>*>(arg);
    auto* gnlh = static_cast<genlmsghdr*>(nlmsg_data(nlmsg_hdr(msg)));
    nlattr* tb[NL80211_ATTR_MAX + 1];
    nlattr* sta[NL80211_STA_INFO_MAX + 1];
    StationInfo info;

    // The access point comes first, before any TDLS peers
    if (*result ||
        nla_parse(tb, NL80211_ATTR_MAX, genlmsg_attrdata(gnlh, 0), genlmsg_attrlen(gnlh, 0),
                  nullptr) ||
        !tb[NL80211_ATTR_MAC] || nla_len(tb[NL80211_ATTR_MAC]) != ETH_ALEN ||
        !tb[NL80211_ATTR_STA_INFO] ||
        nla_parse_nested(sta, NL80211_STA_INFO_MAX, tb[NL80211_ATTR_STA_INFO], nullptr))
        return NL_SKIP;

    memcpy(info.bssid.data(), nla_data(tb[NL80211_ATTR_MAC]), ETH_ALEN);
    info.beacon_rx = getCounter(sta[NL80211_STA_INFO_BEACON_RX]);
    info.signal = getSignal(sta[NL80211_STA_INFO_SIGNAL]);
    info.signal_avg = getSignal(sta[NL80211_STA_INFO_SIGNAL_AVG]);
    info.beacon_signal_avg = getSignal(sta[NL80211_STA_INFO_BEACON_SIGNAL_AVG]);
    info.ack_signal_avg = getSignal(sta[NL80211_STA_INFO_ACK_SIGNAL_AVG]);
    if (sta[NL80211_STA_INFO_TID_STATS]) parseTids(sta[NL80211_STA_INFO_TID_STATS], &info);

    *result = info;
    return NL_SKIP;
}

}  // namespace

std::optional<StationInfo> getStationInfo(unsigned int ifindex) {
    std::optional<StationInfo> result;

    const int err = nl80211Request(
            NL80211_CMD_GET_STATION, NLM_F_DUMP,
            [ifindex](nl_msg* msg) { return nla_put_u32(msg, NL80211_ATTR_IFINDEX, ifindex); },
            stationHandler, &result);

    return err < 0 ? std::nullopt : result;
}
