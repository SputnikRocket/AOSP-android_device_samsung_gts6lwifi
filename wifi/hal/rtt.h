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

#include <hardware_legacy/rtt.h>
#include <hardware_legacy/wifi_hal.h>

/*
 * Distance measuring (802.11mc's fine timing measurement), through cfg80211's
 * peer measurements.
 */

wifi_error halGetRttCapabilities(wifi_interface_handle iface, wifi_rtt_capabilities* capabilities);
wifi_error halRttRangeRequest(wifi_request_id id, wifi_interface_handle iface, unsigned num_configs,
                              wifi_rtt_config configs[], wifi_rtt_event_handler handler);
wifi_error halRttRangeCancel(wifi_request_id id, wifi_interface_handle iface, unsigned num_devices,
                             mac_addr addrs[]);

// Drops the request, if any, without a result
void stopRtt();
