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

#include "PowerEntities.h"

#include <unistd.h>

#include <optional>
#include <utility>

#include <android-base/file.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>

namespace gts6lwifi::powerstats {

using ::android::base::ParseInt;
using ::android::base::ReadFileToString;
using ::android::base::Trim;

namespace {

constexpr int64_t kUsPerMs = 1000;
constexpr int kCpus = 8;

struct SleepState {
    const char* entity;
    const char* state;
    const char* directory;
};

// The same entity's states follow each other
constexpr SleepState kSleepStates[] = {
        // The memory in self-refresh, then the SoC's logic off (CX), then
        // everything but the always-on part, each within the one before
        {"SoC", "DDR", "ddr"},
        {"SoC", "CXSD", "cxsd"},
        {"SoC", "AOSD", "aosd"},
        {"Audio DSP", "Sleep", "adsp"},
        {"Compute DSP", "Sleep", "cdsp"},
        // An island works from its own memory, with the rest of the SoC off
        {"Sensor DSP", "Sleep", "slpi"},
        {"Sensor DSP", "Island", "slpi_island"},
        // Runs the Wi-Fi's firmware
        {"Modem DSP", "Sleep", "modem"},
};

constexpr std::pair<const char*, const char*> kDevices[] = {
        {"GPU", "2c00000.gpu"},
        {"Display", "ae00000.display-subsystem"},
        {"Video codec", "aa00000.video-codec"},
        {"Camera", "acb3000.isp"},
        {"UFS", "1d84000.ufshc"},
        {"USB", "a6f8800.usb"},
};

bool exists(const std::string& path) {
    return access(path.c_str(), F_OK) == 0;
}

std::optional<int64_t> readNumber(const std::string& path) {
    std::string content;
    int64_t value;
    if (path.empty() || !ReadFileToString(path, &content)) return std::nullopt;
    if (!ParseInt(Trim(content), &value)) return std::nullopt;
    return value;
}

void addSleepStates(const std::string& sysfs, std::vector<Entity>* entities) {
    const std::string stats = sysfs + "/devices/platform/soc@0/c3f0000.sram/";

    for (const auto& [entity, state, directory] : kSleepStates) {
        const std::string path = stats + directory;
        if (!exists(path)) continue;

        if (entities->empty() || entities->back().name != entity) entities->push_back({entity, {}});
        entities->back().states.push_back({
                .name = state,
                .timePath = path + "/time_us",
                .timeUnitsPerMs = kUsPerMs,
                .countPath = path + "/count",
                .lastEntryPath = path + "/last_entry_us",
        });
    }
}

void addCpus(const std::string& sysfs, std::vector<Entity>* entities) {
    for (int cpu = 0; cpu < kCpus; cpu++) {
        const std::string idle =
                sysfs + "/devices/system/cpu/cpu" + std::to_string(cpu) + "/cpuidle/state";
        Entity entity{"CPU" + std::to_string(cpu), {}};

        std::string name;
        for (int i = 0; ReadFileToString(idle + std::to_string(i) + "/name", &name); i++) {
            const std::string path = idle + std::to_string(i);
            entity.states.push_back({
                    .name = Trim(name),
                    .timePath = path + "/time",
                    .timeUnitsPerMs = kUsPerMs,
                    .countPath = path + "/usage",
                    .lastEntryPath = "",
            });
        }
        if (!entity.states.empty()) entities->push_back(std::move(entity));
    }
}

void addDevices(const std::string& sysfs, std::vector<Entity>* entities) {
    for (const auto& [name, device] : kDevices) {
        const std::string power = sysfs + "/devices/platform/soc@0/" + device + "/power/";
        const std::string active = power + "runtime_active_time";
        const std::string suspended = power + "runtime_suspended_time";
        if (!exists(active) || !exists(suspended)) continue;

        entities->push_back({name,
                             {{"Active", active, 1, "", ""}, {"Suspended", suspended, 1, "", ""}}});
    }
}

}  // namespace

std::vector<Entity> findEntities(const std::string& sysfs) {
    std::vector<Entity> entities;
    addSleepStates(sysfs, &entities);
    addCpus(sysfs, &entities);
    addDevices(sysfs, &entities);
    return entities;
}

Residency readResidency(const EntityState& state) {
    return {
            .timeMs = readNumber(state.timePath).value_or(0) / state.timeUnitsPerMs,
            .entryCount = readNumber(state.countPath).value_or(0),
            .lastEntryMs = readNumber(state.lastEntryPath).value_or(0) / kUsPerMs,
    };
}

}  // namespace gts6lwifi::powerstats
