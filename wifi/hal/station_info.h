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

#include <linux/if_ether.h>
#include <linux/nl80211.h>
#include <stdint.h>

#include <array>
#include <optional>

struct TidStats {
    uint64_t rx_msdu = 0;
    uint64_t tx_msdu = 0;
    uint64_t tx_retries = 0;
    uint64_t tx_failed = 0;
};

// The access point that a station is connected to, as mac80211 has it
struct StationInfo {
    // The TIDs, then the frames without one
    static constexpr int kNumTids = 17;

    std::array<uint8_t, ETH_ALEN> bssid = {};
    uint64_t beacon_rx = 0;
    int8_t signal = 0;  // dBm, or 0 if unknown
    int8_t signal_avg = 0;
    int8_t beacon_signal_avg = 0;
    int8_t ack_signal_avg = 0;
    std::array<TidStats, kNumTids> tids;
};

// None if @ifindex isn't connected
std::optional<StationInfo> getStationInfo(unsigned int ifindex);
