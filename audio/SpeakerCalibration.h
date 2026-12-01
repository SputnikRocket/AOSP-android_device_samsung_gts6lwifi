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

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace aidl::android::hardware::audio::core::gts6lwifi {

// A speaker's calibration for Cirrus's speaker protection, measured at the
// factory and kept on the EFS partition (cirrus/rdc_cal<suffix> for each
// speaker, cirrus/temp_cal for all): the speaker's DC resistance, in the
// firmware's fixed point (13 fractional bits), and the temperature it was
// measured at, in degrees.
struct SpeakerCalibration {
    uint32_t rdc;
    uint32_t ambient;

    bool operator==(const SpeakerCalibration&) const = default;
};

// Stock's values for a speaker without one (Samsung's cirrus-cal.c)
constexpr SpeakerCalibration kDefaultSpeakerCalibration = {.rdc = 8580, .ambient = 23};

// The calibration's limits: the resistance is a DSP word (24 bits, signed)
constexpr uint32_t kMaxRdc = 0x7fffff;
constexpr uint32_t kMaxAmbient = 100;

// Reads one value from its file's content, as Samsung's kernel does
// (kstrtoint, base 0): a number in decimal, hexadecimal (0x) or octal (0),
// up to a NUL or a newline. Nothing if it isn't one, or is above |max|.
std::optional<uint32_t> parseCalibrationValue(std::string_view content, uint32_t max);

// One of the protection firmware's calibration coefficients, by its name
// (the end of its ALSA control's), and its value
struct CalibrationCoefficient {
    const char* name;
    uint32_t value;
};

// What stock writes to the firmware: the resistance, the temperature, the
// status (1: calibrated) and their checksum (the status plus the resistance)
std::array<CalibrationCoefficient, 4> calibrationCoefficients(
        const SpeakerCalibration& calibration);

// A value as an ALSA control of the DSP's holds it: the DSP's word, big-endian
std::array<uint8_t, 4> toDspWord(uint32_t value);

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
