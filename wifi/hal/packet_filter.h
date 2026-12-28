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
 * The Android packet filter (APF) in the WLAN firmware: a program of
 * Android's, which drops received frames that nobody on the tablet needs.
 */

wifi_error halGetPacketFilterCapabilities(wifi_interface_handle iface, u32* version, u32* max_len);
wifi_error halSetPacketFilter(wifi_interface_handle iface, const u8* program, u32 len);
wifi_error halReadPacketFilter(wifi_interface_handle iface, u32 src_offset, u8* host_dst,
                               u32 length);
