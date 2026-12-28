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

/*
 * The Wi-Fi HAL's vendor library (its "legacy HAL") for the WCN3998 on the
 * upstream ath10k driver. AOSP's Wi-Fi HAL (android.hardware.wifi-service)
 * loads it from /vendor/etc/wifi/vendor_hals/gts6lwifi.xml.
 *
 * Samsung's stock Wi-Fi HAL is the same AOSP service with Qualcomm's library,
 * which drives the downstream qca_cld3 driver through Qualcomm's own nl80211
 * vendor commands. ath10k has none of those: this library uses standard
 * nl80211 (through cfg80211, as any upstream driver) for what Android needs
 * from a vendor HAL:
 *
 *  - the wireless interfaces, and waiting for the driver's (the WLAN firmware
 *    starts on the modem, some time into the boot);
 *  - the country code, which Android sets through the HAL before it starts
 *    an access point on 5 GHz;
 *  - the feature set, from the driver's capabilities;
 *  - the channels usable for each interface mode, under the current
 *    regulatory domain, from which Android picks its access point's;
 *  - the driver and firmware versions, for bug reports;
 *  - wake on WLAN, so that the tablet stays connected while it sleeps;
 *  - another interface for the access point beside the station's;
 *  - statistics of the link and the radio (link_layer_stats.cpp);
 *  - telling when the signal leaves a range (rssi_monitor.cpp);
 *  - measuring the distance to access points (rtt.cpp).
 *
 * One thing has no standard command, but one of Qualcomm's that our ath10k
 * takes as well: the packet filter in the firmware (packet_filter.cpp).
 *
 * The rest is left to the HAL's stubs (WIFI_ERROR_NOT_SUPPORTED): Android
 * then uses wpa_supplicant, hostapd and nl80211 itself, as it does with no HAL.
 */

#define LOG_TAG "WifiHalGts6lwifi"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <linux/ethtool.h>
#include <linux/if_ether.h>
#include <linux/nl80211.h>
#include <linux/rtnetlink.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <poll.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>
#include <netlink/attr.h>
#include <netlink/genl/genl.h>
#include <netlink/msg.h>
#include <netlink/netlink.h>

#include <hardware_legacy/wifi_hal.h>

#include "interface.h"
#include "link_layer_stats.h"
#include "nan.h"
#include "nl80211.h"
#include "packet_filter.h"
#include "rssi_monitor.h"
#include "rtt.h"

struct wifi_info {
    std::mutex lock;
    int stop_fd = -1;  // the event loop runs until this is written to
    // By name, for the whole life of the process, so that handles stay valid
    std::map<std::string, std::unique_ptr<wifi_interface_info>> ifaces;
    std::vector<wifi_interface_handle> handles;  // what wifi_get_ifaces() returns
};

namespace {

// The WLAN firmware starts on the modem, which rmtfs starts in post-fs-data;
// the HAL tries three times, so about a minute in all: long enough for a
// modem that restarts once at boot
constexpr auto kDriverReadyTimeout = std::chrono::seconds(20);
constexpr auto kDriverReadyPoll = std::chrono::milliseconds(100);

std::string wlanIfaceName() {
    char name[PROPERTY_VALUE_MAX];

    property_get("wifi.interface", name, "wlan0");
    return name;
}

struct DirCloser {
    void operator()(DIR* dir) const { closedir(dir); }
};

bool isWirelessIface(const std::string& name) {
    return access(("/sys/class/net/" + name + "/phy80211").c_str(), F_OK) == 0;
}

struct PhyCaps {
    bool found = false;
    bool band_5ghz = false;
    bool ap = false;
    bool p2p_client = false;
    bool p2p_go = false;
    bool tdls = false;
    bool sched_scan = false;
    bool scan_random_mac = false;
    bool rtt = false;
    bool nan = false;
};

// One part of a (split) wiphy dump: the attributes come spread over several
int wiphyHandler(nl_msg* msg, void* arg) {
    auto* caps = static_cast<PhyCaps*>(arg);
    auto* gnlh = static_cast<genlmsghdr*>(nlmsg_data(nlmsg_hdr(msg)));
    nlattr* tb[NL80211_ATTR_MAX + 1];
    nlattr* pos;
    int rem;

    if (nla_parse(tb, NL80211_ATTR_MAX, genlmsg_attrdata(gnlh, 0), genlmsg_attrlen(gnlh, 0),
                  nullptr))
        return NL_SKIP;

    caps->found = true;

    if (tb[NL80211_ATTR_WIPHY_BANDS]) {
        nla_for_each_nested(pos, tb[NL80211_ATTR_WIPHY_BANDS], rem) {
            if (nla_type(pos) == NL80211_BAND_5GHZ) caps->band_5ghz = true;
        }
    }

    if (tb[NL80211_ATTR_SUPPORTED_IFTYPES]) {
        nla_for_each_nested(pos, tb[NL80211_ATTR_SUPPORTED_IFTYPES], rem) {
            switch (nla_type(pos)) {
                case NL80211_IFTYPE_AP:
                    caps->ap = true;
                    break;
                case NL80211_IFTYPE_P2P_CLIENT:
                    caps->p2p_client = true;
                    break;
                case NL80211_IFTYPE_P2P_GO:
                    caps->p2p_go = true;
                    break;
                default:
                    break;
            }
        }
    }

    if (tb[NL80211_ATTR_TDLS_SUPPORT]) caps->tdls = true;

    if (tb[NL80211_ATTR_SCHED_SCAN_MAX_REQS] &&
        nla_get_u32(tb[NL80211_ATTR_SCHED_SCAN_MAX_REQS]) > 0)
        caps->sched_scan = true;

    if (tb[NL80211_ATTR_FEATURE_FLAGS] &&
        (nla_get_u32(tb[NL80211_ATTR_FEATURE_FLAGS]) & NL80211_FEATURE_SCAN_RANDOM_MAC_ADDR))
        caps->scan_random_mac = true;

    // The one kind of peer measurement there is
    if (tb[NL80211_ATTR_PEER_MEASUREMENTS]) caps->rtt = true;

    if (tb[NL80211_ATTR_VENDOR_DATA]) {
        nla_for_each_nested(pos, tb[NL80211_ATTR_VENDOR_DATA], rem) {
            nl80211_vendor_cmd_info info;

            if (nla_len(pos) != sizeof(info)) continue;
            memcpy(&info, nla_data(pos), sizeof(info));
            if (isNanVendorCommand(info)) caps->nan = true;
        }
    }

    return NL_SKIP;
}

// A channel, with its regulatory flags, from the wiphy's bands
struct Channel {
    uint32_t freq = 0;
    int band = -1;  // enum nl80211_band
    bool disabled = false;
    bool no_ir = false;  // no initiating radiation: no access point, no group owner
    bool radar = false;  // DFS
    bool no_ht40_minus = false;
    bool no_ht40_plus = false;
    bool no_80mhz = false;
};

// One part of a (split) wiphy dump: each part has some of a band's channels
int channelsHandler(nl_msg* msg, void* arg) {
    auto* channels = static_cast<std::vector<Channel>*>(arg);
    auto* gnlh = static_cast<genlmsghdr*>(nlmsg_data(nlmsg_hdr(msg)));
    nlattr* tb[NL80211_ATTR_MAX + 1];
    nlattr* band;
    int rem_band;

    if (nla_parse(tb, NL80211_ATTR_MAX, genlmsg_attrdata(gnlh, 0), genlmsg_attrlen(gnlh, 0),
                  nullptr) ||
        !tb[NL80211_ATTR_WIPHY_BANDS])
        return NL_SKIP;

    nla_for_each_nested(band, tb[NL80211_ATTR_WIPHY_BANDS], rem_band) {
        nlattr* tb_band[NL80211_BAND_ATTR_MAX + 1];
        nlattr* freq;
        int rem_freq;

        if (nla_parse_nested(tb_band, NL80211_BAND_ATTR_MAX, band, nullptr) ||
            !tb_band[NL80211_BAND_ATTR_FREQS])
            continue;

        nla_for_each_nested(freq, tb_band[NL80211_BAND_ATTR_FREQS], rem_freq) {
            nlattr* tb_freq[NL80211_FREQUENCY_ATTR_MAX + 1];
            Channel channel;

            if (nla_parse_nested(tb_freq, NL80211_FREQUENCY_ATTR_MAX, freq, nullptr) ||
                !tb_freq[NL80211_FREQUENCY_ATTR_FREQ])
                continue;

            channel.freq = nla_get_u32(tb_freq[NL80211_FREQUENCY_ATTR_FREQ]);
            channel.band = nla_type(band);
            channel.disabled = tb_freq[NL80211_FREQUENCY_ATTR_DISABLED];
            channel.no_ir = tb_freq[NL80211_FREQUENCY_ATTR_NO_IR];
            channel.radar = tb_freq[NL80211_FREQUENCY_ATTR_RADAR];
            channel.no_ht40_minus = tb_freq[NL80211_FREQUENCY_ATTR_NO_HT40_MINUS];
            channel.no_ht40_plus = tb_freq[NL80211_FREQUENCY_ATTR_NO_HT40_PLUS];
            channel.no_80mhz = tb_freq[NL80211_FREQUENCY_ATTR_NO_80MHZ];
            channels->push_back(channel);
        }
    }

    return NL_SKIP;
}

// The legacy HAL's band, for one of nl80211's
uint32_t bandMask(int band) {
    switch (band) {
        case NL80211_BAND_2GHZ:
            return WLAN_MAC_2_4_BAND;
        case NL80211_BAND_5GHZ:
            return WLAN_MAC_5_0_BAND;
        case NL80211_BAND_6GHZ:
            return WLAN_MAC_6_0_BAND;
        case NL80211_BAND_60GHZ:
            return WLAN_MAC_60_0_BAND;
        default:
            return 0;
    }
}

// The widest channel the regulatory rules allow around it
wifi_channel_width maxWidth(const Channel& channel) {
    const bool ht40 = !channel.no_ht40_minus || !channel.no_ht40_plus;

    if (channel.band != NL80211_BAND_2GHZ && ht40 && !channel.no_80mhz) return WIFI_CHAN_WIDTH_80;
    return ht40 ? WIFI_CHAN_WIDTH_40 : WIFI_CHAN_WIDTH_20;
}

// The interface modes (BIT(WIFI_INTERFACE_*)) a channel can be used for: a
// station's anywhere enabled, an access point's or group owner's only where
// it may initiate radiation, and not on DFS channels (no radar detection)
uint32_t usableModes(const Channel& channel) {
    constexpr uint32_t kStationModes = (1 << WIFI_INTERFACE_STA) |
                                       (1 << WIFI_INTERFACE_P2P_CLIENT) |
                                       (1 << WIFI_INTERFACE_TDLS);
    constexpr uint32_t kApModes = (1 << WIFI_INTERFACE_SOFTAP) | (1 << WIFI_INTERFACE_P2P_GO);

    if (channel.disabled) return 0;
    if (channel.no_ir || channel.radar) return kStationModes;
    return kStationModes | kApModes;
}

// The driver's name and version and its firmware's version, from ethtool
bool driverInfo(const std::string& ifname, ethtool_drvinfo* info) {
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    ifreq ifr = {};
    bool ok;

    if (fd < 0) return false;

    *info = {};
    info->cmd = ETHTOOL_GDRVINFO;
    strlcpy(ifr.ifr_name, ifname.c_str(), sizeof(ifr.ifr_name));
    ifr.ifr_data = reinterpret_cast<char*>(info);
    ok = ioctl(fd, SIOCETHTOOL, &ifr) == 0;
    close(fd);

    return ok;
}

wifi_error copyString(const std::string& str, char* buffer, int buffer_size) {
    if (!buffer || buffer_size <= 0) return WIFI_ERROR_INVALID_ARGS;
    strlcpy(buffer, str.c_str(), buffer_size);
    return WIFI_SUCCESS;
}

/*
 * Wake on WLAN. Without it, cfg80211 leaves the network (or stops the access
 * point) at every suspend, and the tablet reconnects at every wake. With it,
 * the firmware keeps the connection while the tablet sleeps, and wakes it
 * for:
 *
 *  - a disconnection: a deauthentication, lost beacons, a channel switch;
 *  - a magic packet;
 *  - any frame to the interface's MAC address: push messages, the network's
 *    group rekeying, routers' unicast ARP and neighbour probes;
 *  - an ARP request for the interface's IPv4 address, from routers that
 *    broadcast them.
 *
 * Other broadcast and multicast frames don't wake it, as on stock. The
 * addresses change (MAC randomization, DHCP), so the event loop follows them
 * over rtnetlink and sets the triggers again.
 */

constexpr size_t kArpFrameLen = ETH_HLEN + 28;  // Ethernet header, IPv4 ARP
constexpr size_t kArpOperOffset = ETH_HLEN + 6;
constexpr size_t kArpTargetIpOffset = ETH_HLEN + 24;
constexpr uint16_t kArpRequest = 1;

// A pattern on a frame, from its Ethernet header (ath10k converts it to an
// 802.11 one), matching the bytes whose bit is set in the mask. Patterns span
// the whole header: ath10k reads that much of each.
class FramePattern {
  public:
    explicit FramePattern(size_t len) : bytes_(len), mask_((len + 7) / 8) {}

    void match(size_t offset, const void* data, size_t len) {
        memcpy(&bytes_[offset], data, len);
        for (size_t i = offset; i < offset + len; i++) mask_[i / 8] |= 1 << (i % 8);
    }

    int put(nl_msg* msg, int index) const {
        nlattr* pattern = nla_nest_start(msg, index);

        if (!pattern || nla_put(msg, NL80211_PKTPAT_MASK, mask_.size(), mask_.data()) < 0 ||
            nla_put(msg, NL80211_PKTPAT_PATTERN, bytes_.size(), bytes_.data()) < 0)
            return -1;
        return nla_nest_end(msg, pattern);
    }

  private:
    std::vector<uint8_t> bytes_;
    std::vector<uint8_t> mask_;
};

// What the triggers depend on
struct WakeAddresses {
    unsigned int ifindex = 0;
    bool has_mac = false;
    std::array<uint8_t, ETH_ALEN> mac = {};
    in_addr_t ipv4 = INADDR_ANY;  // network order

    bool operator==(const WakeAddresses& other) const {
        return ifindex == other.ifindex && has_mac == other.has_mac && mac == other.mac &&
               ipv4 == other.ipv4;
    }
};

int setWowlanTriggers(const WakeAddresses& addresses) {
    std::vector<FramePattern> patterns;

    FramePattern unicast(ETH_HLEN);
    unicast.match(0, addresses.mac.data(), ETH_ALEN);
    patterns.push_back(unicast);

    if (addresses.ipv4 != INADDR_ANY) {
        constexpr uint8_t kBroadcast[ETH_ALEN] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
        const uint16_t type = htons(ETH_P_ARP);
        const uint16_t oper = htons(kArpRequest);
        FramePattern arp(kArpFrameLen);

        arp.match(0, kBroadcast, ETH_ALEN);
        arp.match(offsetof(ethhdr, h_proto), &type, sizeof(type));
        arp.match(kArpOperOffset, &oper, sizeof(oper));
        arp.match(kArpTargetIpOffset, &addresses.ipv4, sizeof(addresses.ipv4));
        patterns.push_back(arp);
    }

    return nl80211Request(
            NL80211_CMD_SET_WOWLAN, 0,
            [&](nl_msg* msg) {
                if (nla_put_u32(msg, NL80211_ATTR_IFINDEX, addresses.ifindex) < 0) return -1;

                nlattr* triggers = nla_nest_start(msg, NL80211_ATTR_WOWLAN_TRIGGERS);
                if (!triggers || nla_put_flag(msg, NL80211_WOWLAN_TRIG_DISCONNECT) < 0 ||
                    nla_put_flag(msg, NL80211_WOWLAN_TRIG_MAGIC_PKT) < 0)
                    return -1;

                nlattr* list = nla_nest_start(msg, NL80211_WOWLAN_TRIG_PKT_PATTERN);
                if (!list) return -1;
                for (size_t i = 0; i < patterns.size(); i++) {
                    if (patterns[i].put(msg, i + 1) < 0) return -1;
                }
                nla_nest_end(msg, list);

                return nla_nest_end(msg, triggers);
            },
            nullptr, nullptr);
}

// Follows the wireless interface's addresses over rtnetlink, and sets the
// wake triggers for them
class WakeOnWlan {
  public:
    explicit WakeOnWlan(std::string ifname) : ifname_(std::move(ifname)) {
        sockaddr_nl addr = {};

        addr.nl_family = AF_NETLINK;
        addr.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR;
        fd_ = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_ROUTE);
        if (fd_ < 0 || bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            ALOGE("Wake on WLAN: rtnetlink: %s", strerror(errno));
            if (fd_ >= 0) close(fd_);
            fd_ = -1;
            return;
        }
        resync();
    }

    ~WakeOnWlan() {
        if (fd_ >= 0) close(fd_);
    }

    WakeOnWlan(const WakeOnWlan&) = delete;
    WakeOnWlan& operator=(const WakeOnWlan&) = delete;

    int fd() const { return fd_; }

    // Reads what has come, then sets the triggers if the addresses changed
    void onEvents() {
        if (fd_ < 0) return;

        while (true) {
            const ssize_t len = recv(fd_, buffer_.data(), buffer_.size(), 0);

            if (len < 0) {
                if (errno == EINTR) continue;
                // Events were lost: ask for the addresses again
                if (errno == ENOBUFS) {
                    resync();
                    continue;
                }
                if (errno != EAGAIN) ALOGE("Wake on WLAN: rtnetlink: %s", strerror(errno));
                break;
            }

            int rem = len;
            for (auto* nlh = reinterpret_cast<nlmsghdr*>(buffer_.data()); nlmsg_ok(nlh, rem);
                 nlh = nlmsg_next(nlh, &rem)) {
                if (nlh->nlmsg_type == RTM_NEWLINK || nlh->nlmsg_type == RTM_DELLINK)
                    parseLink(nlh);
                else if (nlh->nlmsg_type == RTM_NEWADDR || nlh->nlmsg_type == RTM_DELADDR)
                    parseAddr(nlh);
            }
        }

        apply();
    }

  private:
    // Asks for the interface, then for the IPv4 addresses: the replies come
    // as the events do
    void resync() {
        ifinfomsg link = {};
        ifaddrmsg addr = {};

        current_ = {};

        link.ifi_family = AF_UNSPEC;
        std::unique_ptr<nl_msg, decltype(&nlmsg_free)> getLink(
                nlmsg_alloc_simple(RTM_GETLINK, NLM_F_REQUEST), nlmsg_free);
        if (!getLink || nlmsg_append(getLink.get(), &link, sizeof(link), NLMSG_ALIGNTO) < 0 ||
            nla_put_string(getLink.get(), IFLA_IFNAME, ifname_.c_str()) < 0)
            return;
        send(getLink.get());

        addr.ifa_family = AF_INET;
        std::unique_ptr<nl_msg, decltype(&nlmsg_free)> getAddr(
                nlmsg_alloc_simple(RTM_GETADDR, NLM_F_REQUEST | NLM_F_DUMP), nlmsg_free);
        if (!getAddr || nlmsg_append(getAddr.get(), &addr, sizeof(addr), NLMSG_ALIGNTO) < 0) return;
        send(getAddr.get());
    }

    void send(nl_msg* msg) {
        nlmsghdr* nlh = nlmsg_hdr(msg);

        nlh->nlmsg_seq = ++seq_;
        if (::send(fd_, nlh, nlh->nlmsg_len, 0) < 0)
            ALOGE("Wake on WLAN: rtnetlink: %s", strerror(errno));
    }

    void parseLink(nlmsghdr* nlh) {
        const auto* link = static_cast<const ifinfomsg*>(nlmsg_data(nlh));
        const unsigned int ifindex = link->ifi_index;
        nlattr* tb[IFLA_MAX + 1];

        if (nlmsg_parse(nlh, sizeof(*link), tb, IFLA_MAX, nullptr) < 0) return;

        if (tb[IFLA_IFNAME] ? ifname_ != nla_get_string(tb[IFLA_IFNAME])
                            : ifindex != current_.ifindex)
            return;

        if (nlh->nlmsg_type == RTM_DELLINK || ifindex != current_.ifindex) {
            current_ = {};
            if (nlh->nlmsg_type == RTM_DELLINK) return;
            current_.ifindex = ifindex;
        }
        // Wireless events come as links without the address
        if (tb[IFLA_ADDRESS] && nla_len(tb[IFLA_ADDRESS]) == ETH_ALEN) {
            memcpy(current_.mac.data(), nla_data(tb[IFLA_ADDRESS]), ETH_ALEN);
            current_.has_mac = true;
        }
    }

    void parseAddr(nlmsghdr* nlh) {
        const auto* addr = static_cast<const ifaddrmsg*>(nlmsg_data(nlh));
        nlattr* tb[IFA_MAX + 1];
        in_addr_t ipv4;

        if (addr->ifa_family != AF_INET || !current_.ifindex ||
            addr->ifa_index != current_.ifindex || (addr->ifa_flags & IFA_F_SECONDARY) ||
            nlmsg_parse(nlh, sizeof(*addr), tb, IFA_MAX, nullptr) < 0 || !tb[IFA_LOCAL] ||
            nla_len(tb[IFA_LOCAL]) != sizeof(ipv4))
            return;

        memcpy(&ipv4, nla_data(tb[IFA_LOCAL]), sizeof(ipv4));
        if (nlh->nlmsg_type == RTM_NEWADDR)
            current_.ipv4 = ipv4;
        else if (current_.ipv4 == ipv4)
            current_.ipv4 = INADDR_ANY;
    }

    void apply() {
        if (!supported_ || !current_.ifindex || !current_.has_mac || current_ == applied_) return;

        const int err = setWowlanTriggers(current_);
        if (err == -EOPNOTSUPP) {
            ALOGW("Wake on WLAN: not supported by the driver or firmware");
            supported_ = false;
            return;
        }
        if (err < 0) {
            ALOGE("Wake on WLAN: cannot set the triggers: %s", strerror(-err));
            return;
        }

        ALOGI("Wake on WLAN: on disconnection, magic packet, unicast%s",
              current_.ipv4 != INADDR_ANY ? ", ARP request" : "");
        applied_ = current_;
    }

    const std::string ifname_;
    int fd_ = -1;
    uint32_t seq_ = 0;
    bool supported_ = true;
    WakeAddresses current_;
    WakeAddresses applied_;
    // Large enough for any rtnetlink message, dumps included
    std::array<char, 32768> buffer_;
};

/*
 * The library's functions
 */

wifi_error halInitialize(wifi_handle* handle) {
    // One state for the life of the process: the HAL stops the library, and
    // starts it again, at every chip mode change.
    static wifi_info* state = new wifi_info();

    if (!handle) return WIFI_ERROR_INVALID_ARGS;

    std::lock_guard<std::mutex> lock(state->lock);
    // The HAL waits for the last event loop to return before starting again
    if (state->stop_fd >= 0) close(state->stop_fd);
    state->stop_fd = eventfd(0, EFD_CLOEXEC);
    if (state->stop_fd < 0) {
        ALOGE("eventfd: %s", strerror(errno));
        return WIFI_ERROR_UNKNOWN;
    }

    *handle = state;
    return WIFI_SUCCESS;
}

wifi_error halWaitForDriverReady() {
    const std::string name = wlanIfaceName();
    const auto deadline = std::chrono::steady_clock::now() + kDriverReadyTimeout;

    while (!isWirelessIface(name)) {
        if (std::chrono::steady_clock::now() >= deadline) {
            ALOGE("%s did not appear: is the WLAN firmware up?", name.c_str());
            return WIFI_ERROR_TIMED_OUT;
        }
        std::this_thread::sleep_for(kDriverReadyPoll);
    }

    return WIFI_SUCCESS;
}

void halCleanup(wifi_handle handle, wifi_cleaned_up_handler handler) {
    stopRtt();
    stopNan();

    if (handle) {
        const uint64_t stop = 1;
        std::lock_guard<std::mutex> lock(handle->lock);

        if (handle->stop_fd >= 0 && write(handle->stop_fd, &stop, sizeof(stop)) != sizeof(stop))
            ALOGE("Cannot stop the event loop: %s", strerror(errno));
    }

    // Synchronously, on the caller's thread, as the HAL expects
    if (handler) handler(handle);
}

// Follows the interface's addresses for wake on WLAN, and the signal for its
// monitoring, until stopped
void halEventLoop(wifi_handle handle) {
    int stop_fd;

    if (!handle) return;
    {
        std::lock_guard<std::mutex> lock(handle->lock);
        stop_fd = handle->stop_fd;
    }

    WakeOnWlan wake(wlanIfaceName());
    wake.onEvents();

    // poll() skips the rtnetlink socket if it couldn't be opened (fd -1)
    pollfd pfds[] = {
            {.fd = stop_fd, .events = POLLIN, .revents = 0},
            {.fd = wake.fd(), .events = POLLIN, .revents = 0},
            {.fd = RssiMonitor::get().fd(), .events = POLLIN, .revents = 0},
    };
    while (true) {
        if (poll(pfds, std::size(pfds), -1) < 0) {
            if (errno == EINTR) continue;
            ALOGE("Event loop: %s", strerror(errno));
            return;
        }
        if (pfds[0].revents) return;
        if (pfds[1].revents) wake.onEvents();
        if (pfds[2].revents) RssiMonitor::get().onEvents();
    }
}

wifi_error halGetIfaces(wifi_handle handle, int* num, wifi_interface_handle** interfaces) {
    if (!handle || !num || !interfaces) return WIFI_ERROR_INVALID_ARGS;

    std::unique_ptr<DIR, DirCloser> dir(opendir("/sys/class/net"));
    if (!dir) return WIFI_ERROR_UNKNOWN;

    std::lock_guard<std::mutex> lock(handle->lock);
    handle->handles.clear();
    while (dirent* entry = readdir(dir.get())) {
        const std::string name = entry->d_name;

        if (name[0] == '.' || !isWirelessIface(name)) continue;

        auto& iface = handle->ifaces[name];
        if (!iface) {
            iface = std::make_unique<wifi_interface_info>();
            iface->name = name;
        }
        handle->handles.push_back(iface.get());
    }

    *num = handle->handles.size();
    *interfaces = handle->handles.data();
    return WIFI_SUCCESS;
}

wifi_error halGetIfaceName(wifi_interface_handle iface, char* name, size_t size) {
    if (!iface || !name || size < iface->name.size() + 1) return WIFI_ERROR_INVALID_ARGS;

    strlcpy(name, iface->name.c_str(), size);
    return WIFI_SUCCESS;
}

wifi_error halGetSupportedFeatureSet(wifi_interface_handle iface, feature_set* set) {
    PhyCaps caps;

    if (!iface || !set) return WIFI_ERROR_INVALID_ARGS;

    const unsigned int ifindex = if_nametoindex(iface->name.c_str());
    if (!ifindex) return WIFI_ERROR_NOT_AVAILABLE;

    int err = nl80211Request(
            NL80211_CMD_GET_WIPHY, NLM_F_DUMP,
            [ifindex](nl_msg* msg) {
                if (nla_put_u32(msg, NL80211_ATTR_IFINDEX, ifindex) < 0) return -1;
                return nla_put_flag(msg, NL80211_ATTR_SPLIT_WIPHY_DUMP);
            },
            wiphyHandler, &caps);
    if (err < 0 || !caps.found) {
        ALOGE("Cannot read %s's capabilities: %s", iface->name.c_str(), strerror(-err));
        return err < 0 ? errnoToWifiError(err) : WIFI_ERROR_UNKNOWN;
    }

    // Passpoint (WIFI_FEATURE_HOTSPOT): wpa_supplicant does its GAS/ANQP. The
    // statistics and the signal's monitoring are mac80211's.
    *set = WIFI_FEATURE_INFRA | WIFI_FEATURE_HOTSPOT | WIFI_FEATURE_LINK_LAYER_STATS |
           WIFI_FEATURE_RSSI_MONITOR;
    if (caps.band_5ghz) *set |= WIFI_FEATURE_INFRA_5G;
    if (caps.ap) *set |= WIFI_FEATURE_SOFT_AP;
    if (caps.p2p_client && caps.p2p_go) *set |= WIFI_FEATURE_P2P;
    if (caps.tdls) *set |= WIFI_FEATURE_TDLS;
    if (caps.sched_scan) *set |= WIFI_FEATURE_PNO;
    if (caps.scan_random_mac) *set |= WIFI_FEATURE_SCAN_RAND;
    if (caps.rtt) *set |= WIFI_FEATURE_D2AP_RTT;
    if (caps.nan) *set |= WIFI_FEATURE_NAN;

    return WIFI_SUCCESS;
}

/*
 * The first interface is the driver's own. Android asks for others, for an
 * access point while the first stays connected to a network. The driver gives
 * them an address, which Android replaces.
 */
wifi_error halCreateVirtualInterface(wifi_handle handle, const char* ifname,
                                     wifi_interface_type iface_type) {
    nl80211_iftype type;

    if (!handle || !ifname) return WIFI_ERROR_INVALID_ARGS;
    if (if_nametoindex(ifname)) return WIFI_SUCCESS;

    switch (iface_type) {
        case WIFI_INTERFACE_TYPE_STA:
            type = NL80211_IFTYPE_STATION;
            break;
        case WIFI_INTERFACE_TYPE_AP:
            type = NL80211_IFTYPE_AP;
            break;
        default:
            return WIFI_ERROR_NOT_SUPPORTED;
    }

    const unsigned int first = if_nametoindex(wlanIfaceName().c_str());
    if (!first) return WIFI_ERROR_NOT_AVAILABLE;

    const int err = nl80211Request(
            NL80211_CMD_NEW_INTERFACE, 0,
            [&](nl_msg* msg) {
                if (nla_put_u32(msg, NL80211_ATTR_IFINDEX, first) < 0 ||
                    nla_put_string(msg, NL80211_ATTR_IFNAME, ifname) < 0)
                    return -1;
                return nla_put_u32(msg, NL80211_ATTR_IFTYPE, type);
            },
            nullptr, nullptr);
    if (err < 0) ALOGE("Cannot create %s: %s", ifname, strerror(-err));

    return errnoToWifiError(err);
}

wifi_error halDeleteVirtualInterface(wifi_handle handle, const char* ifname) {
    if (!handle || !ifname) return WIFI_ERROR_INVALID_ARGS;
    if (ifname == wlanIfaceName()) return WIFI_SUCCESS;

    const unsigned int ifindex = if_nametoindex(ifname);
    if (!ifindex) return WIFI_SUCCESS;

    const int err = nl80211Request(
            NL80211_CMD_DEL_INTERFACE, 0,
            [ifindex](nl_msg* msg) { return nla_put_u32(msg, NL80211_ATTR_IFINDEX, ifindex); },
            nullptr, nullptr);
    if (err < 0) ALOGE("Cannot delete %s: %s", ifname, strerror(-err));

    return errnoToWifiError(err);
}

// The regulatory domain is global: the interface doesn't matter
wifi_error halSetCountryCode(wifi_interface_handle /*iface*/, const char* country_code) {
    if (!country_code || strlen(country_code) != 2) return WIFI_ERROR_INVALID_ARGS;

    const std::string alpha2 = country_code;
    int err = nl80211Request(
            NL80211_CMD_REQ_SET_REG, 0,
            [&alpha2](nl_msg* msg) {
                return nla_put_string(msg, NL80211_ATTR_REG_ALPHA2, alpha2.c_str());
            },
            nullptr, nullptr);
    if (err == -EALREADY) err = 0;
    if (err < 0)
        ALOGE("Cannot set the country code to %s: %s", alpha2.c_str(), strerror(-err));
    else
        ALOGI("Country code: %s", alpha2.c_str());

    return errnoToWifiError(err);
}

/*
 * The channels usable now, under the current regulatory domain, for the
 * given bands and interface modes. Android takes its access point's
 * channels from these: without a country (the world domain), no 5 GHz
 * channel allows one. The filters (cellular coexistence, concurrency, NAN)
 * have nothing to remove here.
 */
wifi_error halGetUsableChannels(wifi_handle handle, u32 band_mask, u32 iface_mode_mask,
                                u32 /*filter_mask*/, u32 max_size, u32* size,
                                wifi_usable_channel* usable) {
    std::vector<Channel> channels;

    if (!handle || !size || (max_size && !usable)) return WIFI_ERROR_INVALID_ARGS;
    *size = 0;

    // The device has one wiphy
    int err = nl80211Request(
            NL80211_CMD_GET_WIPHY, NLM_F_DUMP,
            [](nl_msg* msg) { return nla_put_flag(msg, NL80211_ATTR_SPLIT_WIPHY_DUMP); },
            channelsHandler, &channels);
    if (err < 0) {
        ALOGE("Cannot read the channels: %s", strerror(-err));
        return errnoToWifiError(err);
    }

    // By frequency: with several wiphys, a channel usable on any of them
    std::map<uint32_t, wifi_usable_channel> byFreq;
    for (const Channel& channel : channels) {
        const uint32_t modes = usableModes(channel) & iface_mode_mask;

        if (!(bandMask(channel.band) & band_mask) || !modes) continue;

        const wifi_usable_channel entryValue = {
                .freq = static_cast<wifi_channel>(channel.freq),
                .width = maxWidth(channel),
                .iface_mode_mask = modes,
        };
        auto [entry, added] = byFreq.try_emplace(channel.freq, entryValue);
        if (!added) {
            entry->second.iface_mode_mask |= modes;
            entry->second.width = std::max(entry->second.width, maxWidth(channel));
        }
    }

    for (const auto& [freq, channel] : byFreq) {
        if (*size >= max_size) break;
        usable[(*size)++] = channel;
    }

    return WIFI_SUCCESS;
}

wifi_error halGetDriverVersion(wifi_interface_handle iface, char* buffer, int buffer_size) {
    ethtool_drvinfo info;

    if (!iface) return WIFI_ERROR_INVALID_ARGS;
    if (!driverInfo(iface->name, &info)) return WIFI_ERROR_NOT_AVAILABLE;

    return copyString(std::string(info.driver) + " " + info.version, buffer, buffer_size);
}

wifi_error halGetFirmwareVersion(wifi_interface_handle iface, char* buffer, int buffer_size) {
    ethtool_drvinfo info;

    if (!iface) return WIFI_ERROR_INVALID_ARGS;
    if (!driverInfo(iface->name, &info)) return WIFI_ERROR_NOT_AVAILABLE;

    return copyString(info.fw_version, buffer, buffer_size);
}

}  // namespace

wifi_error init_wifi_vendor_hal_func_table(wifi_hal_fn* fn) {
    if (!fn) return WIFI_ERROR_INVALID_ARGS;

    fn->wifi_initialize = halInitialize;
    fn->wifi_wait_for_driver_ready = halWaitForDriverReady;
    fn->wifi_cleanup = halCleanup;
    fn->wifi_event_loop = halEventLoop;
    fn->wifi_get_ifaces = halGetIfaces;
    fn->wifi_get_iface_name = halGetIfaceName;
    fn->wifi_get_supported_feature_set = halGetSupportedFeatureSet;
    fn->wifi_set_country_code = halSetCountryCode;
    fn->wifi_get_usable_channels = halGetUsableChannels;
    fn->wifi_get_driver_version = halGetDriverVersion;
    fn->wifi_get_firmware_version = halGetFirmwareVersion;
    fn->wifi_virtual_interface_create = halCreateVirtualInterface;
    fn->wifi_virtual_interface_delete = halDeleteVirtualInterface;
    fn->wifi_set_link_stats = halSetLinkStats;
    fn->wifi_get_link_stats = halGetLinkStats;
    fn->wifi_clear_link_stats = halClearLinkStats;
    fn->wifi_start_rssi_monitoring = halStartRssiMonitoring;
    fn->wifi_stop_rssi_monitoring = halStopRssiMonitoring;
    fn->wifi_get_rtt_capabilities = halGetRttCapabilities;
    fn->wifi_rtt_range_request = halRttRangeRequest;
    fn->wifi_rtt_range_cancel = halRttRangeCancel;
    fn->wifi_nan_register_handler = halNanRegisterHandler;
    fn->wifi_nan_get_capabilities = halNanGetCapabilities;
    fn->wifi_nan_enable_request = halNanEnable;
    fn->wifi_nan_disable_request = halNanDisable;
    fn->wifi_nan_config_request = halNanConfig;
    fn->wifi_nan_publish_request = halNanPublish;
    fn->wifi_nan_publish_cancel_request = halNanPublishCancel;
    fn->wifi_nan_subscribe_request = halNanSubscribe;
    fn->wifi_nan_subscribe_cancel_request = halNanSubscribeCancel;
    fn->wifi_nan_transmit_followup_request = halNanTransmitFollowup;
    fn->wifi_get_packet_filter_capabilities = halGetPacketFilterCapabilities;
    fn->wifi_set_packet_filter = halSetPacketFilter;
    fn->wifi_read_packet_filter = halReadPacketFilter;

    return WIFI_SUCCESS;
}
