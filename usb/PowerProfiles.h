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

#include <cstddef>
#include <string>
#include <vector>

namespace gts6lwifi::usb {

// Power that a side of the port may take or give: what Rp advertises, or an
// object of its USB PD capabilities. Fields that a kind doesn't have are 0.
struct PowerProfile {
    enum class Kind { RP_DEFAULT, RP_1_5A, RP_3_0A, FIXED, VARIABLE, BATTERY, PPS, AVS };

    Kind kind = Kind::RP_DEFAULT;
    int minMv = 0;
    int maxMv = 0;  // the voltage of a fixed supply
    int maxMa = 0;
    int maxMw = 0;
    // Of an adjustable voltage supply, from 9 to 15 V and from 15 to 20 V
    int max15vMa = 0;
    int max20vMa = 0;

    bool operator==(const PowerProfile&) const = default;
};

// What a sink's and a source's profiles have in common
struct PowerMatch {
    size_t sink = 0;
    size_t source = 0;
    PowerProfile result;

    bool operator==(const PowerMatch&) const = default;
};

// What Rp advertises, up to its largest current
std::vector<PowerProfile> rpProfiles(int defaultMa, int maxMa);

// The objects in a directory of the kernel's USB Power Delivery class:
// sink-capabilities, or source-capabilities
std::vector<PowerProfile> readPowerProfiles(const std::string& path);

std::vector<PowerMatch> matchPowerProfiles(const std::vector<PowerProfile>& sink,
                                           const std::vector<PowerProfile>& source);

}  // namespace gts6lwifi::usb
