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

#include <cstdint>
#include <string>
#include <vector>

namespace gts6lwifi::powerstats {

// Since the kernel's start
struct Residency {
    int64_t timeMs = 0;
    int64_t entryCount = 0;   // 0 where the kernel doesn't count
    int64_t lastEntryMs = 0;  // 0 where the kernel doesn't tell
};

// A state of a part of the tablet, as files of the kernel with a number each
struct EntityState {
    std::string name;
    std::string timePath;
    int64_t timeUnitsPerMs;
    std::string countPath;
    std::string lastEntryPath;  // microseconds
};

struct Entity {
    std::string name;
    std::vector<EntityState> states;
};

// The parts of the tablet whose power states the kernel measures: the SoC as a
// whole and its remote processors (qcom_stats), the CPUs (cpuidle), and
// devices that are switched off while unused (runtime power management). Those
// that this kernel doesn't have are left out.
std::vector<Entity> findEntities(const std::string& sysfs = "/sys");

// All zero where there is nothing to read yet: a remote processor only reports
// its sleep once its firmware runs
Residency readResidency(const EntityState& state);

}  // namespace gts6lwifi::powerstats
