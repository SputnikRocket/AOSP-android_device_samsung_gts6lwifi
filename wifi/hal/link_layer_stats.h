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

#include <hardware_legacy/wifi_hal.h>

/*
 * Statistics of the link, as mac80211 counts them, and of the radio, as the
 * firmware does (ath10k has them in the survey). The kernel always counts:
 * nothing has to be started, and nothing can be reset.
 */

wifi_error halSetLinkStats(wifi_interface_handle iface, wifi_link_layer_params params);
wifi_error halGetLinkStats(wifi_request_id id, wifi_interface_handle iface,
                           wifi_stats_result_handler handler);
wifi_error halClearLinkStats(wifi_interface_handle iface, u32 stats_clear_req_mask,
                             u32* stats_clear_rsp_mask, u8 stop_req, u8* stop_rsp);
