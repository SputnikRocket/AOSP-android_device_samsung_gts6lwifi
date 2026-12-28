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

#include <linux/nl80211.h>

#include <hardware_legacy/wifi_hal.h>

/*
 * Neighbor awareness networking (Wi-Fi Aware): devices nearby publish and find
 * services, and exchange messages, without a network. The WLAN firmware does
 * all of it; its messages go through the driver, by a vendor command.
 */

wifi_error halNanRegisterHandler(wifi_interface_handle iface, NanCallbackHandler handlers);
wifi_error halNanGetCapabilities(transaction_id id, wifi_interface_handle iface);
wifi_error halNanEnable(transaction_id id, wifi_interface_handle iface, NanEnableRequest* request);
wifi_error halNanDisable(transaction_id id, wifi_interface_handle iface);
wifi_error halNanConfig(transaction_id id, wifi_interface_handle iface, NanConfigRequest* request);
wifi_error halNanPublish(transaction_id id, wifi_interface_handle iface,
                         NanPublishRequest* request);
wifi_error halNanPublishCancel(transaction_id id, wifi_interface_handle iface,
                               NanPublishCancelRequest* request);
wifi_error halNanSubscribe(transaction_id id, wifi_interface_handle iface,
                           NanSubscribeRequest* request);
wifi_error halNanSubscribeCancel(transaction_id id, wifi_interface_handle iface,
                                 NanSubscribeCancelRequest* request);
wifi_error halNanTransmitFollowup(transaction_id id, wifi_interface_handle iface,
                                  NanTransmitFollowupRequest* request);

// Whether one of the wiphy's vendor commands is NAN's
bool isNanVendorCommand(const nl80211_vendor_cmd_info& info);

// Closes the socket, on which the driver disables NAN
void stopNan();
