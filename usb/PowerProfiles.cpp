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

#include "PowerProfiles.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <system_error>

#include <android-base/file.h>

namespace gts6lwifi::usb {

using Kind = PowerProfile::Kind;

namespace {

constexpr int kRpMv = 5000;

// A number with its unit: "5000mV"
int readNumber(const std::string& path) {
    std::string content;
    if (!::android::base::ReadFileToString(path, &content)) return 0;
    return atoi(content.c_str());
}

// Sources have a maximum where sinks have what they operate at
int readLimit(const std::string& path, const std::string& what) {
    return std::max(readNumber(path + "/maximum_" + what),
                    readNumber(path + "/operational_" + what));
}

std::optional<PowerProfile> readPowerProfile(const std::string& path, const std::string& type) {
    PowerProfile profile;

    if (type == "fixed_supply") {
        profile.kind = Kind::FIXED;
        profile.maxMv = readNumber(path + "/voltage");
        profile.maxMa = readLimit(path, "current");
        return profile;
    }
    if (type == "spr_adjustable_voltage_supply") {
        profile.kind = Kind::AVS;
        profile.max15vMa = readNumber(path + "/maximum_current_9V_to_15V");
        profile.max20vMa = readNumber(path + "/maximum_current_15V_to_20V");
        return profile;
    }

    profile.minMv = readNumber(path + "/minimum_voltage");
    profile.maxMv = readNumber(path + "/maximum_voltage");
    if (type == "variable_supply") {
        profile.kind = Kind::VARIABLE;
        profile.maxMa = readLimit(path, "current");
    } else if (type == "battery") {
        profile.kind = Kind::BATTERY;
        profile.maxMw = readLimit(path, "power");
    } else if (type == "programmable_supply") {
        profile.kind = Kind::PPS;
        profile.maxMa = readLimit(path, "current");
    } else {
        return std::nullopt;
    }
    return profile;
}

std::optional<PowerProfile> match(const PowerProfile& sink, const PowerProfile& source) {
    // What the source has, as far as the sink takes it
    PowerProfile result = source;
    result.maxMa = std::min(sink.maxMa, source.maxMa);

    // A sink with a variable supply takes a fixed one in its range
    if (sink.kind == Kind::VARIABLE && source.kind == Kind::FIXED &&
        source.maxMv >= sink.minMv && source.maxMv <= sink.maxMv) {
        return result;
    }
    if (sink.kind != source.kind) return std::nullopt;

    switch (sink.kind) {
        case Kind::RP_DEFAULT:
        case Kind::RP_1_5A:
        case Kind::RP_3_0A:
            return result;
        case Kind::FIXED:
            if (sink.maxMv != source.maxMv) return std::nullopt;
            return result;
        case Kind::PPS:
            // The source has to cover the sink's range
            if (source.minMv > sink.minMv || source.maxMv < sink.maxMv) return std::nullopt;
            result.minMv = sink.minMv;
            result.maxMv = sink.maxMv;
            return result;
        case Kind::AVS:
            result.max15vMa = std::min(sink.max15vMa, source.max15vMa);
            result.max20vMa = std::min(sink.max20vMa, source.max20vMa);
            if (result.max15vMa <= 0 && result.max20vMa <= 0) return std::nullopt;
            return result;
        case Kind::VARIABLE:
        case Kind::BATTERY:
            // A source's own voltage varies: the sink has to take all of it
            if (source.minMv < sink.minMv || source.maxMv > sink.maxMv) return std::nullopt;
            result.maxMw = std::min(sink.maxMw, source.maxMw);
            return result;
    }
}

}  // namespace

std::vector<PowerProfile> rpProfiles(int defaultMa, int maxMa) {
    std::vector<PowerProfile> profiles = {
            {.kind = Kind::RP_DEFAULT, .maxMv = kRpMv, .maxMa = defaultMa}};
    if (maxMa >= 1500) profiles.push_back({.kind = Kind::RP_1_5A, .maxMv = kRpMv, .maxMa = 1500});
    if (maxMa >= 3000) profiles.push_back({.kind = Kind::RP_3_0A, .maxMv = kRpMv, .maxMa = 3000});
    return profiles;
}

std::vector<PowerProfile> readPowerProfiles(const std::string& path) {
    // By their position, which starts the directory's name: "1:fixed_supply"
    std::map<int, PowerProfile> objects;
    std::error_code error;
    std::filesystem::directory_iterator entry(path, error);

    while (!error && entry != std::filesystem::directory_iterator()) {
        const std::string name = entry->path().filename();
        if (const size_t colon = name.find(':'); colon != std::string::npos) {
            if (const auto profile = readPowerProfile(entry->path(), name.substr(colon + 1))) {
                objects.emplace(atoi(name.c_str()), *profile);
            }
        }
        entry.increment(error);
    }

    std::vector<PowerProfile> profiles;
    for (const auto& [position, profile] : objects) profiles.push_back(profile);
    return profiles;
}

std::vector<PowerMatch> matchPowerProfiles(const std::vector<PowerProfile>& sink,
                                           const std::vector<PowerProfile>& source) {
    std::vector<PowerMatch> matches;
    for (size_t i = 0; i < sink.size(); i++) {
        for (size_t j = 0; j < source.size(); j++) {
            if (const auto result = match(sink[i], source[j])) matches.push_back({i, j, *result});
        }
    }
    return matches;
}

}  // namespace gts6lwifi::usb
