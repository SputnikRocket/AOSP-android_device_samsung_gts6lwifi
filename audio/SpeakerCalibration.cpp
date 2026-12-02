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

#include "SpeakerCalibration.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace aidl::android::hardware::audio::core::gts6lwifi {

std::optional<uint32_t> parseCalibrationValue(std::string_view content, uint32_t max) {
    // The text, up to a NUL (the files are padded with them) and a newline
    content = content.substr(0, content.find('\0'));
    if (!content.empty() && content.back() == '\n') content.remove_suffix(1);
    if (content.empty() || content.front() == '-' || content.front() == '+' ||
        content.front() == ' ') {
        return std::nullopt;
    }

    const std::string text(content);
    char* end = nullptr;
    errno = 0;
    const unsigned long long value = strtoull(text.c_str(), &end, 0);
    if (errno != 0 || end != text.c_str() + text.size() || value > max) return std::nullopt;
    return static_cast<uint32_t>(value);
}

std::array<CalibrationCoefficient, 4> calibrationCoefficients(
        const SpeakerCalibration& calibration) {
    constexpr uint32_t kCalibrated = 1;
    return {{
            {"CAL_R", calibration.rdc},
            {"CAL_AMBIENT", calibration.ambient},
            {"CAL_STATUS", kCalibrated},
            {"CAL_CHECKSUM", kCalibrated + calibration.rdc},
    }};
}

std::array<uint8_t, 4> toDspWord(uint32_t value) {
    return {static_cast<uint8_t>(value >> 24), static_cast<uint8_t>(value >> 16),
            static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
}

uint32_t fromDspWord(const std::array<uint8_t, 4>& word) {
    return uint32_t{word[0]} << 24 | uint32_t{word[1]} << 16 | uint32_t{word[2]} << 8 | word[3];
}

std::string describeStatus(const ProtectionStatus& status) {
    std::string description;
    for (size_t i = 0; i < kStatusCoefficients.size(); i++) {
        const StatusCoefficient& coefficient = kStatusCoefficients[i];
        if (!description.empty()) description += ", ";
        description += coefficient.name;
        if (!status[i]) {
            description += " ?";
        } else if (coefficient.fractionalBits == 0) {
            description += " " + std::to_string(*status[i]);
        } else {
            char value[32];
            snprintf(value, sizeof(value), " %.2f",
                     double(*status[i]) / double(1u << coefficient.fractionalBits));
            description += value;
        }
    }
    return description;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
