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

#include "rssi_monitor.h"

#include <errno.h>
#include <linux/nl80211.h>
#include <net/if.h>
#include <string.h>

#include <algorithm>
#include <vector>

#include <log/log.h>
#include <netlink/attr.h>
#include <netlink/genl/ctrl.h>
#include <netlink/genl/genl.h>
#include <netlink/msg.h>

#include "interface.h"
#include "nl80211.h"
#include "station_info.h"

namespace {

// The kernel tells each time that the signal crosses one of the thresholds,
// which ascend. A single 0 stops it.
int setThresholds(unsigned int ifindex, const std::vector<int32_t>& thresholds) {
    return nl80211Request(
            NL80211_CMD_SET_CQM, 0,
            [&](nl_msg* msg) {
                if (nla_put_u32(msg, NL80211_ATTR_IFINDEX, ifindex) < 0) return -1;

                nlattr* cqm = nla_nest_start(msg, NL80211_ATTR_CQM);
                if (!cqm ||
                    nla_put(msg, NL80211_ATTR_CQM_RSSI_THOLD,
                            thresholds.size() * sizeof(thresholds[0]), thresholds.data()) < 0 ||
                    nla_put_u32(msg, NL80211_ATTR_CQM_RSSI_HYST, 0) < 0)
                    return -1;
                return nla_nest_end(msg, cqm);
            },
            nullptr, nullptr);
}

}  // namespace

RssiMonitor& RssiMonitor::get() {
    static RssiMonitor* monitor = new RssiMonitor();
    return *monitor;
}

RssiMonitor::RssiMonitor() : sock_(nl_socket_alloc(), nl_socket_free) {
    if (!sock_ || genl_connect(sock_.get()) || nl_socket_set_nonblocking(sock_.get())) {
        ALOGE("Signal monitoring: cannot open the event socket");
        sock_.reset();
        return;
    }

    group_ = genl_ctrl_resolve_grp(sock_.get(), NL80211_GENL_NAME, NL80211_MULTICAST_GROUP_MLME);
    if (group_ < 0) ALOGE("Signal monitoring: no multicast group");

    // Events carry no sequence number of ours
    nl_socket_disable_seq_check(sock_.get());
    nl_socket_modify_cb(
            sock_.get(), NL_CB_VALID, NL_CB_CUSTOM,
            [](nl_msg* msg, void* arg) -> int {
                static_cast<RssiMonitor*>(arg)->onCqmEvent(msg);
                return NL_OK;
            },
            this);
}

int RssiMonitor::fd() const {
    return sock_ ? nl_socket_get_fd(sock_.get()) : -1;
}

void RssiMonitor::onEvents() {
    // Reads all that has come: the socket doesn't block
    if (sock_) nl_recvmsgs_default(sock_.get());
}

void RssiMonitor::onCqmEvent(nl_msg* msg) {
    auto* gnlh = static_cast<genlmsghdr*>(nlmsg_data(nlmsg_hdr(msg)));
    nlattr* tb[NL80211_ATTR_MAX + 1];
    nlattr* cqm[NL80211_ATTR_CQM_MAX + 1];
    wifi_rssi_event_handler handler;
    wifi_request_id id;
    unsigned int ifindex;

    if (gnlh->cmd != NL80211_CMD_NOTIFY_CQM ||
        nla_parse(tb, NL80211_ATTR_MAX, genlmsg_attrdata(gnlh, 0), genlmsg_attrlen(gnlh, 0),
                  nullptr) ||
        !tb[NL80211_ATTR_IFINDEX] || !tb[NL80211_ATTR_CQM] ||
        nla_parse_nested(cqm, NL80211_ATTR_CQM_MAX, tb[NL80211_ATTR_CQM], nullptr) ||
        !cqm[NL80211_ATTR_CQM_RSSI_THRESHOLD_EVENT] || !cqm[NL80211_ATTR_CQM_RSSI_LEVEL])
        return;

    const auto rssi = static_cast<s8>(nla_get_s32(cqm[NL80211_ATTR_CQM_RSSI_LEVEL]));
    {
        std::lock_guard<std::mutex> lock(lock_);

        ifindex = nla_get_u32(tb[NL80211_ATTR_IFINDEX]);
        // It also tells when the signal comes back into the range
        if (ifindex != ifindex_ || (rssi >= min_rssi_ && rssi <= max_rssi_)) return;
        handler = handler_;
        id = id_;
    }

    // Without the lock: the HAL has one of its own, which it holds in calls
    auto station = getStationInfo(ifindex);
    if (station) handler.on_rssi_threshold_breached(id, station->bssid.data(), rssi);
}

wifi_error RssiMonitor::start(wifi_request_id id, wifi_interface_handle iface, s8 max_rssi,
                              s8 min_rssi, wifi_rssi_event_handler handler) {
    if (!iface || !handler.on_rssi_threshold_breached || min_rssi > max_rssi)
        return WIFI_ERROR_INVALID_ARGS;
    if (!sock_ || group_ < 0) return WIFI_ERROR_NOT_SUPPORTED;

    const unsigned int ifindex = if_nametoindex(iface->name.c_str());
    if (!ifindex || !getStationInfo(ifindex)) return WIFI_ERROR_NOT_AVAILABLE;

    std::vector<int32_t> thresholds = {std::min<int32_t>(min_rssi, -1)};
    if (max_rssi > thresholds[0] && max_rssi < 0) thresholds.push_back(max_rssi);

    std::lock_guard<std::mutex> lock(lock_);
    if (ifindex_) return WIFI_ERROR_BUSY;

    int err = nl_socket_add_membership(sock_.get(), group_);
    if (err < 0) {
        ALOGE("Signal monitoring: cannot listen: %s", nl_geterror(err));
        return WIFI_ERROR_UNKNOWN;
    }

    err = setThresholds(ifindex, thresholds);
    if (err < 0) {
        ALOGE("Signal monitoring: cannot set the range: %s", strerror(-err));
        nl_socket_drop_membership(sock_.get(), group_);
        return errnoToWifiError(err);
    }

    ifindex_ = ifindex;
    id_ = id;
    max_rssi_ = max_rssi;
    min_rssi_ = min_rssi;
    handler_ = handler;
    return WIFI_SUCCESS;
}

wifi_error RssiMonitor::stop(wifi_request_id id, wifi_interface_handle iface) {
    if (!iface) return WIFI_ERROR_INVALID_ARGS;

    std::lock_guard<std::mutex> lock(lock_);
    if (!ifindex_ || id != id_) return WIFI_ERROR_INVALID_REQUEST_ID;

    // The interface may be gone, and the kernel forgets the range with the
    // connection: there is nothing to do about an error
    setThresholds(ifindex_, {0});
    nl_socket_drop_membership(sock_.get(), group_);
    ifindex_ = 0;
    return WIFI_SUCCESS;
}

wifi_error halStartRssiMonitoring(wifi_request_id id, wifi_interface_handle iface, s8 max_rssi,
                                  s8 min_rssi, wifi_rssi_event_handler handler) {
    return RssiMonitor::get().start(id, iface, max_rssi, min_rssi, handler);
}

wifi_error halStopRssiMonitoring(wifi_request_id id, wifi_interface_handle iface) {
    return RssiMonitor::get().stop(id, iface);
}
