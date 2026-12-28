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

#include "packet_filter.h"

#include <errno.h>
#include <linux/nl80211.h>
#include <net/if.h>
#include <string.h>

#include <functional>

#include <log/log.h>
#include <netlink/attr.h>
#include <netlink/genl/genl.h>
#include <netlink/msg.h>

#include "interface.h"
#include "nl80211.h"

namespace {

// ath10k's vendor command (drivers/net/wireless/ath/ath10k/apf.h), a subset of
// Qualcomm's (qca-vendor.h in wpa_supplicant)
constexpr uint32_t kVendorIdQca = 0x001374;
constexpr uint32_t kSubcmdPacketFilter = 83;

enum PacketFilterSubcmd : uint32_t {
    PACKET_FILTER_SET = 1,
    PACKET_FILTER_GET = 2,
    PACKET_FILTER_READ = 4,
};

enum PacketFilterAttr {
    PACKET_FILTER_ATTR_SUBCMD = 1,
    PACKET_FILTER_ATTR_VERSION = 2,
    PACKET_FILTER_ATTR_SIZE = 4,
    PACKET_FILTER_ATTR_CURRENT_OFFSET = 5,
    PACKET_FILTER_ATTR_PROGRAM = 6,
    PACKET_FILTER_ATTR_MAX = PACKET_FILTER_ATTR_PROGRAM,
};

int packetFilterRequest(wifi_interface_handle iface, PacketFilterSubcmd subcmd,
                        const std::function<int(nl_msg*)>& fill, nl_recvmsg_msg_cb_t valid,
                        void* arg) {
    const unsigned int ifindex = if_nametoindex(iface->name.c_str());
    if (!ifindex) return -ENODEV;

    return nl80211Request(
            NL80211_CMD_VENDOR, 0,
            [&](nl_msg* msg) {
                if (nla_put_u32(msg, NL80211_ATTR_IFINDEX, ifindex) < 0 ||
                    nla_put_u32(msg, NL80211_ATTR_VENDOR_ID, kVendorIdQca) < 0 ||
                    nla_put_u32(msg, NL80211_ATTR_VENDOR_SUBCMD, kSubcmdPacketFilter) < 0)
                    return -1;

                nlattr* data = nla_nest_start(msg, NL80211_ATTR_VENDOR_DATA | NLA_F_NESTED);
                if (!data || nla_put_u32(msg, PACKET_FILTER_ATTR_SUBCMD, subcmd) < 0 ||
                    (fill && fill(msg) < 0))
                    return -1;
                return nla_nest_end(msg, data);
            },
            valid, arg);
}

// Splits a reply into the vendor command's attributes
bool parseReply(nl_msg* msg, nlattr* tb[PACKET_FILTER_ATTR_MAX + 1]) {
    auto* gnlh = static_cast<genlmsghdr*>(nlmsg_data(nlmsg_hdr(msg)));
    nlattr* attrs[NL80211_ATTR_MAX + 1];

    return !nla_parse(attrs, NL80211_ATTR_MAX, genlmsg_attrdata(gnlh, 0),
                      genlmsg_attrlen(gnlh, 0), nullptr) &&
           attrs[NL80211_ATTR_VENDOR_DATA] &&
           !nla_parse_nested(tb, PACKET_FILTER_ATTR_MAX, attrs[NL80211_ATTR_VENDOR_DATA], nullptr);
}

struct Capabilities {
    bool found = false;
    uint32_t version = 0;
    uint32_t max_len = 0;
};

int capabilitiesHandler(nl_msg* msg, void* arg) {
    auto* caps = static_cast<Capabilities*>(arg);
    nlattr* tb[PACKET_FILTER_ATTR_MAX + 1];

    if (parseReply(msg, tb) && tb[PACKET_FILTER_ATTR_VERSION] && tb[PACKET_FILTER_ATTR_SIZE]) {
        caps->version = nla_get_u32(tb[PACKET_FILTER_ATTR_VERSION]);
        caps->max_len = nla_get_u32(tb[PACKET_FILTER_ATTR_SIZE]);
        caps->found = true;
    }
    return NL_SKIP;
}

struct Memory {
    bool found = false;
    u8* dst;
    u32 len;
};

int memoryHandler(nl_msg* msg, void* arg) {
    auto* memory = static_cast<Memory*>(arg);
    nlattr* tb[PACKET_FILTER_ATTR_MAX + 1];

    if (parseReply(msg, tb) && tb[PACKET_FILTER_ATTR_PROGRAM] &&
        static_cast<u32>(nla_len(tb[PACKET_FILTER_ATTR_PROGRAM])) == memory->len) {
        memcpy(memory->dst, nla_data(tb[PACKET_FILTER_ATTR_PROGRAM]), memory->len);
        memory->found = true;
    }
    return NL_SKIP;
}

}  // namespace

wifi_error halGetPacketFilterCapabilities(wifi_interface_handle iface, u32* version, u32* max_len) {
    Capabilities caps;

    if (!iface || !version || !max_len) return WIFI_ERROR_INVALID_ARGS;

    const int err =
            packetFilterRequest(iface, PACKET_FILTER_GET, nullptr, capabilitiesHandler, &caps);
    if (err < 0) return errnoToWifiError(err);
    if (!caps.found) return WIFI_ERROR_UNKNOWN;

    *version = caps.version;
    *max_len = caps.max_len;
    return WIFI_SUCCESS;
}

wifi_error halSetPacketFilter(wifi_interface_handle iface, const u8* program, u32 len) {
    if (!iface || (len && !program)) return WIFI_ERROR_INVALID_ARGS;

    const int err = packetFilterRequest(
            iface, PACKET_FILTER_SET,
            [&](nl_msg* msg) {
                return len ? nla_put(msg, PACKET_FILTER_ATTR_PROGRAM, len, program) : 0;
            },
            nullptr, nullptr);
    if (err < 0) ALOGE("Cannot set %s's packet filter: %s", iface->name.c_str(), strerror(-err));

    return errnoToWifiError(err);
}

wifi_error halReadPacketFilter(wifi_interface_handle iface, u32 src_offset, u8* host_dst,
                               u32 length) {
    if (!iface || !host_dst) return WIFI_ERROR_INVALID_ARGS;

    Memory memory{.dst = host_dst, .len = length};
    const int err = packetFilterRequest(
            iface, PACKET_FILTER_READ,
            [&](nl_msg* msg) {
                if (nla_put_u32(msg, PACKET_FILTER_ATTR_CURRENT_OFFSET, src_offset) < 0) return -1;
                return nla_put_u32(msg, PACKET_FILTER_ATTR_SIZE, length);
            },
            memoryHandler, &memory);
    if (err < 0) return errnoToWifiError(err);

    return memory.found ? WIFI_SUCCESS : WIFI_ERROR_UNKNOWN;
}
