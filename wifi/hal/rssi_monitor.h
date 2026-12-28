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

#include <memory>
#include <mutex>

#include <netlink/netlink.h>

#include <hardware_legacy/wifi_hal.h>

/*
 * Tells Android when the signal of the access point leaves a range, so that
 * it needn't poll: mac80211 compares each beacon's (nl80211's connection
 * quality monitor). The HAL has one such request at a time.
 */
class RssiMonitor {
  public:
    static RssiMonitor& get();

    // Of the event socket, or -1. Stays the same.
    int fd() const;
    void onEvents();

    wifi_error start(wifi_request_id id, wifi_interface_handle iface, s8 max_rssi, s8 min_rssi,
                     wifi_rssi_event_handler handler);
    wifi_error stop(wifi_request_id id, wifi_interface_handle iface);

  private:
    RssiMonitor();

    void onCqmEvent(nl_msg* msg);

    std::mutex lock_;
    std::unique_ptr<nl_sock, decltype(&nl_socket_free)> sock_;
    int group_ = -1;
    unsigned int ifindex_ = 0;  // 0 if not monitoring
    wifi_request_id id_ = 0;
    s8 max_rssi_ = 0;
    s8 min_rssi_ = 0;
    wifi_rssi_event_handler handler_ = {};
};

wifi_error halStartRssiMonitoring(wifi_request_id id, wifi_interface_handle iface, s8 max_rssi,
                                  s8 min_rssi, wifi_rssi_event_handler handler);
wifi_error halStopRssiMonitoring(wifi_request_id id, wifi_interface_handle iface);
