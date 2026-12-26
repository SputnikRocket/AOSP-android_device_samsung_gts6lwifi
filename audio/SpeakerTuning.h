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
#include <cstddef>
#include <cstdint>

#include "SpeakerRouting.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

// The stock firmware's tuning of the speakers, which its "Sound Booster"
// effect applies to the media it plays on them: an equalizer for each
// speaker, and dynamics that depend on the volume. Our processing of it is
// in SpeakerDsp.h.

// The volume steps: the media volume's 15 steps, and silence (step 0)
constexpr size_t kVolumeSteps = 16;

// The bands whose dynamics are set separately
constexpr size_t kTuningBands = 12;

// The tuning at one volume step: the same for the four speakers
struct VolumeStepTuning {
    // The bands' dynamics: each band's gain curve, from its gain at low
    // levels (dB) and its level at full scale (dB), and how fast the gain
    // follows the level (ms)
    bool bandsEnabled;
    std::array<int8_t, kTuningBands> bandGainDb;
    std::array<int8_t, kTuningBands> bandFullScaleDb;
    std::array<int16_t, kTuningBands> bandAttackMs;
    std::array<int16_t, kTuningBands> bandReleaseMs;

    // A slow boost of quiet passages, before the bands (dB)
    int8_t quietBoostDb;

    // A full-band compressor, after the bands: a gain at low levels (dB),
    // and the level it keeps loud passages to (dB)
    bool compressorEnabled;
    int8_t compressorGainDb;
    int8_t compressorCeilingDb;
    int16_t compressorAttackMs;
    int16_t compressorReleaseMs;

    // The peak limiter's level (dB), and the gain after it (dB)
    int8_t limiterDb;
    int8_t outputGainDb;
};

extern const std::array<VolumeStepTuning, kVolumeSteps> kVolumeStepTuning;

// A peaking equalizer filter: its centre, its bandwidth, and its gain
struct EqFilter {
    float frequencyHz;
    float bandwidthHz;
    float gainDb;
};

constexpr size_t kEqFilters = 8;
using SpeakerEq = std::array<EqFilter, kEqFilters>;

// Each speaker's equalizer, in the order of the sound card's channels
extern const std::array<SpeakerEq, kSpeakerCount> kSpeakerEq;

// The corner of every speaker's high-pass filter
constexpr float kHighPassHz = 75;

// The volume step for the stream's volume: its gain, as a factor
int volumeStepFor(float gain);

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
