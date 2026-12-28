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
 * Android gives a stream's sound in the layout the app has it in: stereo from
 * its mixer, or 4.0 to 7.1.4 from one app alone (the direct output). What
 * isn't stereo becomes a bed of five: left, right, centre, and the surround on
 * the left and right (ITU-R BS.775's, for the levels as well). Then the corners
 * of the screen:
 *
 *  - Stereo plays from both corners of its side, as stock does.
 *  - Of a bed, the front plays at the top and the surround at the bottom, which
 *    is the end nearer to the listener with the tablet on a table. The centre
 *    plays from all four, so that voices come from the middle of the screen,
 *    and as loud as they are in stereo.
 *  - The lows of a side play from both of its corners. Nobody hears where
 *    they come from, and one of these speakers alone has little of them.
 */

#include "ChannelBed.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <type_traits>

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

constexpr float kLowsToHz = 200;
constexpr float kFullScale = 32768;
constexpr float kFullScale24 = 1 << 23;
constexpr float kFullScale32 = 1u << 31;

// The positions, in the order of their bits, on the bed: left, right, centre,
// surround left and right
constexpr float kHalf = 0.5f;
constexpr std::array<std::array<float, kBedChannelCount>, 20> kPositions = {{
        {1, 0, 0, 0, 0},                    // front left
        {0, 1, 0, 0, 0},                    // front right
        {0, 0, 1, 0, 0},                    // front centre
        {0, 0, 1, 0, 0},                    // low frequencies
        {0, 0, 0, 1, 0},                    // back left
        {0, 0, 0, 0, 1},                    // back right
        {kHalfPower, 0, kHalf, 0, 0},       // front left of centre
        {0, kHalfPower, kHalf, 0, 0},       // front right of centre
        {0, 0, 0, kHalfPower, kHalfPower},  // back centre
        {0, 0, 0, 1, 0},                    // side left
        {0, 0, 0, 0, 1},                    // side right
        {kHalf, kHalf, 0, kHalf, kHalf},    // top centre
        {kHalfPower, 0, 0, 0, 0},           // top front left
        {kHalf, kHalf, 0, 0, 0},            // top front centre
        {0, kHalfPower, 0, 0, 0},           // top front right
        {0, 0, 0, kHalfPower, 0},           // top back left
        {0, 0, 0, kHalf, kHalf},            // top back centre
        {0, 0, 0, 0, kHalfPower},           // top back right
        {kHalf, 0, 0, kHalf, 0},            // top side left
        {0, kHalf, 0, 0, kHalf},            // top side right
}};
constexpr uint32_t kFront = 0x3;
constexpr uint32_t kBacks = 1 << 4 | 1 << 5;
constexpr uint32_t kSides = 1 << 9 | 1 << 10;

}  // namespace

ChannelBed::ChannelBed(uint32_t channelMask, float sampleRate)
    : mChannels(channelMask == kFront ? kStereoChannelCount : kBedChannelCount),
      mValid((channelMask & kFront) == kFront && channelMask >> kPositions.size() == 0),
      mLowPass(1 - std::exp(-2 * std::numbers::pi_v<float> * kLowsToHz / sampleRate)) {
    // With both, the backs and the sides share the surround
    const bool shared = (channelMask & kBacks) != 0 && (channelMask & kSides) != 0;
    for (size_t bit = 0; bit < kPositions.size(); bit++) {
        const uint32_t position = 1u << bit;
        if ((channelMask & position) == 0) continue;
        std::array<float, kBedChannelCount> gains = kPositions[bit];
        if (shared && (position & (kBacks | kSides)) != 0) {
            for (float& gain : gains) gain *= kHalfPower;
        }
        mGains.push_back(gains);
    }
    mVolumes.assign(mGains.size(), 1);
    mTargetVolumes = mVolumes;
}

void ChannelBed::setVolumes(const std::vector<float>& volumes) {
    std::copy_n(volumes.begin(), std::min(volumes.size(), mTargetVolumes.size()),
                mTargetVolumes.begin());
}

template <typename Sample>
void ChannelBed::gatherFrom(const Sample* frames, float* bed, size_t frameCount) {
    constexpr float kScale = std::is_same_v<Sample, int16_t> ? 1 / kFullScale : 1;
    constexpr float kStep = 1 / kVolumeFrames;
    for (size_t i = 0; i < frameCount; i++, bed += mChannels) {
        std::fill_n(bed, mChannels, 0.0f);
        for (size_t c = 0; c < mGains.size(); c++) {
            float& volume = mVolumes[c];
            volume += std::clamp(mTargetVolumes[c] - volume, -kStep, kStep);
            const float sample = static_cast<float>(*frames++) * kScale * volume;
            for (size_t b = 0; b < mChannels; b++) bed[b] += sample * mGains[c][b];
        }
    }
}

void ChannelBed::gather(const int16_t* frames, float* bed, size_t frameCount) {
    gatherFrom(frames, bed, frameCount);
}

void ChannelBed::gather(const float* frames, float* bed, size_t frameCount) {
    gatherFrom(frames, bed, frameCount);
}

void ChannelBed::toCorners(const float* bed, float* corners, size_t frameCount) {
    if (isStereo()) {
        for (size_t i = 0; i < frameCount;
             i++, bed += kStereoChannelCount, corners += kCornerCount) {
            corners[kTopLeft] = corners[kBottomLeft] = bed[kBedLeft];
            corners[kTopRight] = corners[kBottomRight] = bed[kBedRight];
        }
        return;
    }
    for (size_t i = 0; i < frameCount; i++, bed += kBedChannelCount, corners += kCornerCount) {
        corners[kTopLeft] = bed[kBedLeft];
        corners[kTopRight] = bed[kBedRight];
        corners[kBottomLeft] = bed[kBedSurroundLeft];
        corners[kBottomRight] = bed[kBedSurroundRight];
        for (size_t c = 0; c < kCornerCount; c++) {
            mLows[c] += (corners[c] - mLows[c]) * mLowPass;
        }
        const float centre = bed[kBedCentre] * kHalfPower;
        for (size_t c = 0; c < kCornerCount; c++) {
            corners[c] += centre + mLows[(c + 2) % kCornerCount];  // the side's other corner
        }
    }
}

void ChannelBed::reset() {
    mLows = {};
    mVolumes = mTargetVolumes;
}

void toInt16(const float* samples, int16_t* out, size_t count) {
    for (size_t i = 0; i < count; i++) {
        out[i] = static_cast<int16_t>(
                std::lrint(std::clamp(samples[i] * kFullScale, -kFullScale, kFullScale - 1)));
    }
}

void toFloat(const int16_t* samples, float* out, size_t count) {
    for (size_t i = 0; i < count; i++) out[i] = static_cast<float>(samples[i]) / kFullScale;
}

void toInt24(const float* samples, uint8_t* out, size_t count) {
    for (size_t i = 0; i < count; i++) {
        const auto sample = static_cast<uint32_t>(
                std::lrint(std::clamp(samples[i] * kFullScale24, -kFullScale24, kFullScale24 - 1)));
        *out++ = static_cast<uint8_t>(sample);
        *out++ = static_cast<uint8_t>(sample >> 8);
        *out++ = static_cast<uint8_t>(sample >> 16);
    }
}

void toFloat24(const uint8_t* samples, float* out, size_t count) {
    for (size_t i = 0; i < count; i++, samples += 3) {
        // In the upper bytes, for the sign
        const auto sample =
                static_cast<int32_t>(uint32_t{samples[0]} << 8 | uint32_t{samples[1]} << 16 |
                                     uint32_t{samples[2]} << 24);
        out[i] = static_cast<float>(sample) / kFullScale32;
    }
}

void toInt24(const float* samples, int32_t* out, size_t count) {
    for (size_t i = 0; i < count; i++) {
        out[i] = static_cast<int32_t>(
                std::lrint(std::clamp(samples[i] * kFullScale24, -kFullScale24, kFullScale24 - 1)));
    }
}

void toFloat24(const int32_t* samples, float* out, size_t count) {
    for (size_t i = 0; i < count; i++) {
        // In the upper bytes, for the sign
        const auto sample = static_cast<int32_t>(static_cast<uint32_t>(samples[i]) << 8);
        out[i] = static_cast<float>(sample) / kFullScale32;
    }
}

void toInt32(const float* samples, int32_t* out, size_t count) {
    // The largest float below full scale
    constexpr float kMax = kFullScale32 - 128;
    for (size_t i = 0; i < count; i++) {
        out[i] = static_cast<int32_t>(
                std::lrint(std::clamp(samples[i] * kFullScale32, -kFullScale32, kMax)));
    }
}

void toFloat(const int32_t* samples, float* out, size_t count) {
    for (size_t i = 0; i < count; i++) out[i] = static_cast<float>(samples[i]) / kFullScale32;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
