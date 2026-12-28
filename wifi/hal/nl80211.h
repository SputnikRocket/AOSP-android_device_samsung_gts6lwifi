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

#include <functional>

#include <netlink/msg.h>
#include <netlink/netlink.h>

#include <hardware_legacy/wifi_hal.h>

/*
 * nl80211 requests, one socket each: they are few, and that keeps them
 * independent of the HAL's threads. A request whose events only come to its own
 * socket brings that.
 */

// Sends @cmd with the attributes @fill puts, passing each reply to @valid.
// Returns 0, or a negative errno.
int nl80211Request(uint8_t cmd, int flags, const std::function<int(nl_msg*)>& fill,
                   nl_recvmsg_msg_cb_t valid, void* arg);

// The same, on @sock, which is connected. Without @valid, what comes before the
// kernel's answer goes to the socket's own callback.
int nl80211Request(nl_sock* sock, uint8_t cmd, int flags, const std::function<int(nl_msg*)>& fill,
                   nl_recvmsg_msg_cb_t valid, void* arg);

// The HAL's error, for a negative errno or 0
wifi_error errnoToWifiError(int err);
