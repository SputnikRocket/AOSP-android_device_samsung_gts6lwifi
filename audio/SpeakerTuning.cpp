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

/*
 * The stock firmware's speaker tuning: the parameters its Sound Booster
 * engine takes for this tablet's speakers (Samsung's "Music" mode, which
 * plays media), as an analysis of the engine and of how it reads them found
 * them. The four speakers share the dynamics, and each has its own
 * equalizer.
 */

#include "SpeakerTuning.h"

#include <cmath>

namespace aidl::android::hardware::audio::core::gts6lwifi {

// For each volume step: bandsEnabled, bandGainDb, bandFullScaleDb,
// bandAttackMs, bandReleaseMs, quietBoostDb, compressorEnabled,
// compressorGainDb, compressorCeilingDb, compressorAttackMs,
// compressorReleaseMs, limiterDb, outputGainDb. At step 0 the engine mutes
// its output. Not stock's, as the speakers rattled (X11), then strained
// (X12), from step 13 or 14 here with the equalizer's bass, where they play
// clean to step 15 without it: the limiter of steps 14 and 15 is at -3 dB
// rather than 0 dB, and steps 13, 14 and 15 cap the two bass bands (to
// 175 Hz, and 175 to 376 Hz) 2, 4 and 6 dB lower than step 12 does, and the
// next two (376 to 900 Hz) 1, 2 and 3 dB lower: stock's own trend, lower
// caps for louder steps, which it stops at step 11, carried on.
// clang-format off
const std::array<VolumeStepTuning, kVolumeSteps> kVolumeStepTuning = {{
        // Step 0: silence
        {false,
         {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
         {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
         {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
         {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
         0, false, 0, 0, 0, 0, 0, -100},
        // Step 1
        {true,
         {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
         {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         0, true, 0, 0, 10, 50, 0, 0},
        // Step 2
        {true,
         {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
         {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         0, true, 1, -1, 10, 50, 0, 0},
        // Step 3
        {true,
         {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
         {0, 0, -1, -1, 0, 0, 0, 0, 0, 0, 0, 0},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         0, true, 1, -1, 10, 100, 0, 0},
        // Step 4
        {true,
         {0, 1, 1, 0, -1, 0, 0, 0, 0, 0, 1, 1},
         {0, 0, -3, -2, 0, 0, 0, 0, 0, 0, 0, 0},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         1, true, 1, -1, 10, 100, 0, 0},
        // Step 5
        {true,
         {0, 1, 1, 0, -1, 0, 0, 0, 0, 0, 1, 1},
         {-1, -1, -5, -4, -1, -1, -1, -1, -1, -1, -1, -1},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         1, true, 1, -2, 10, 100, 0, 0},
        // Step 6
        {true,
         {0, 1, 1, 0, -1, 0, 0, 0, 0, 0, 1, 1},
         {-3, -3, -6, -5, -3, -3, -3, -3, -3, -2, -2, -2},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         1, true, 1, -2, 10, 100, 0, 0},
        // Step 7
        {true,
         {0, 1, 1, 0, -1, 0, 0, 0, 0, 0, 1, 1},
         {-5, -5, -8, -7, -5, -5, -5, -5, -5, -3, -3, -3},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         1, true, 1, -2, 10, 100, 0, 0},
        // Step 8
        {true,
         {0, 2, 1, 0, -2, 0, 0, 0, 0, 0, 1, 2},
         {-8, -8, -10, -9, -8, -8, -8, -8, -8, -4, -4, -4},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         2, true, 1, -2, 10, 100, 0, 0},
        // Step 9
        {true,
         {1, 2, 1, -1, -2, -1, 0, -1, 0, 1, 1, 2},
         {-10, -10, -12, -11, -10, -10, -10, -10, -10, -5, -5, -5},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         2, true, 1, -3, 10, 100, 0, 0},
        // Step 10
        {true,
         {1, 2, 2, -1, -2, -1, 0, -1, 0, 1, 2, 2},
         {-11, -11, -14, -13, -12, -12, -12, -12, -12, -6, -6, -6},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         2, true, 1, -3, 10, 100, 0, 0},
        // Step 11
        {true,
         {1, 2, 2, -1, -2, -1, 0, -1, 0, 1, 2, 2},
         {-12, -12, -16, -13, -13, -13, -13, -13, -13, -7, -7, -7},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         2, true, 2, -3, 10, 100, 0, 0},
        // Step 12
        {true,
         {1, 3, 2, -1, -3, -1, 0, -1, 0, 1, 2, 3},
         {-12, -12, -16, -14, -13, -13, -13, -13, -13, -7, -7, -7},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         3, true, 2, -3, 10, 100, 0, 0},
        // Step 13
        {true,
         {1, 3, 2, -1, -3, -1, 0, -1, 0, 1, 2, 3},
         {-14, -14, -17, -15, -13, -13, -13, -13, -13, -7, -7, -7},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         3, true, 2, -4, 10, 100, 0, 0},
        // Step 14
        {true,
         {1, 3, 2, -1, -3, -1, 0, -1, 0, 1, 2, 3},
         {-16, -16, -18, -16, -13, -13, -13, -13, -13, -7, -7, -7},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         3, true, 2, -4, 10, 100, -3, 0},
        // Step 15
        {true,
         {1, 3, 2, -1, -3, -1, 0, -1, 0, 1, 2, 3},
         {-18, -18, -19, -17, -13, -13, -13, -13, -13, -7, -7, -7},
         {25, 10, 10, 10, 25, 25, 25, 25, 25, 25, 25, 25},
         {250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250, 250},
         3, true, 2, -4, 10, 100, -3, 0},
}};

// For each speaker: its filters' centre (Hz), bandwidth (Hz) and gain (dB)
const std::array<SpeakerEq, kSpeakerCount> kSpeakerEq = {{
        // FL
        {{{157, 166, 5}, {340, 234, 3}, {718, 415, -6}, {2527, 1137, 2},
          {3710, 851, -9}, {4184, 1103, -4}, {7049, 4761, 5}, {704, 120, -3}}},
        // FR
        {{{155, 151, 5}, {324, 196, 3}, {711, 360, -6}, {2685, 1194, 3},
          {4010, 1185, -4}, {4303, 802, -11}, {7282, 2329, 5}, {704, 120, -2}}},
        // RL
        {{{154, 175, 5}, {327, 232, 2}, {626, 182, -2}, {816, 399, -6},
          {2275, 1661, 1}, {4615, 960, -11}, {7390, 3706, 4}, {704, 120, -2}}},
        // RR
        {{{157, 161, 5}, {322, 180, 3}, {711, 337, -6}, {2405, 658, 3},
          {4085, 1070, -9}, {5006, 771, -4}, {7400, 2922, 5}, {704, 120, -2}}},
}};
// clang-format on

namespace {

// The media volume at each step, as stock's effect takes it for the
// speakers: in its volume table's units, where 100 is 0 dB and each unit
// 1 dB, the fractions dropped. Step 0 is silence. (audio_policy_volumes.xml
// has the same steps, with their fractions.)
constexpr std::array<int, kVolumeSteps> kStepVolume = {0,  57, 61, 66, 70, 74, 78, 81,
                                                       83, 85, 88, 90, 92, 94, 97, 100};

constexpr float kEpsilon = 1e-5f;

float toDb(float gain) {
    return 20 * std::log10(gain + kEpsilon);
}

// A volume is at a step from halfway between the step's level and the one
// below's
std::array<float, kVolumeSteps> stepThresholds() {
    std::array<float, kVolumeSteps> level;
    for (size_t i = 0; i < kVolumeSteps; i++) {
        const auto db = static_cast<float>(kStepVolume[i] - 100);
        level[i] = toDb(i == 0 ? 0 : std::pow(10.0f, db / 20));
    }
    std::array<float, kVolumeSteps> threshold = {};
    for (size_t i = 1; i < kVolumeSteps; i++) {
        threshold[i] = (level[i - 1] + level[i]) / 2;
    }
    return threshold;
}

}  // namespace

int volumeStepFor(float gain) {
    static const std::array<float, kVolumeSteps> kThresholds = stepThresholds();
    const float db = toDb(gain);
    for (size_t i = kVolumeSteps - 1; i > 0; i--) {
        if (db >= kThresholds[i]) {
            return static_cast<int>(i);
        }
    }
    return 0;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
