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

#include "ChannelBed.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

namespace aidl::android::hardware::audio::core::gts6lwifi {
namespace {

constexpr float kRate = 48000;
constexpr uint32_t kStereo = 0x3;
constexpr uint32_t k5Point1 = 0x3f;       // FL FR FC LFE BL BR
constexpr uint32_t k5Point1Side = 0x60f;  // the same with SL SR
constexpr uint32_t k7Point1 = 0x63f;

// One channel alone, a sine: how loud it is at each corner
std::vector<float> corners(uint32_t mask, size_t channel, float hz) {
    ChannelBed bed(mask, kRate);
    EXPECT_TRUE(bed.isValid());
    constexpr size_t kFrames = 9600;
    std::vector<float> in(kFrames * bed.inputChannels());
    for (size_t i = 0; i < kFrames; i++) {
        in[i * bed.inputChannels() + channel] =
                std::sin(2 * std::numbers::pi_v<float> * hz * static_cast<float>(i) / kRate);
    }
    std::vector<float> between(kFrames * bed.channels());
    std::vector<float> out(kFrames * kCornerCount);
    bed.gather(in.data(), between.data(), kFrames);
    bed.toCorners(between.data(), out.data(), kFrames);
    std::vector<float> levels(kCornerCount);
    for (size_t i = kFrames / 2; i < kFrames; i++) {
        for (size_t c = 0; c < kCornerCount; c++) {
            levels[c] = std::max(levels[c], std::abs(out[i * kCornerCount + c]));
        }
    }
    return levels;
}

TEST(ChannelBedTest, Layouts) {
    EXPECT_TRUE(ChannelBed(kStereo, kRate).isStereo());
    EXPECT_EQ(ChannelBed(kStereo, kRate).channels(), kStereoChannelCount);
    // 4.0, 5.0, 5.1, 6.1, 7.1, 5.1.2, 5.1.4, 7.1.2, 7.1.4
    for (uint32_t mask : {0x33u, 0x603u, 0x37u, 0x3fu, 0x60fu, 0x13fu, 0x63fu, 0xc003fu, 0x2d03fu,
                          0xc063fu, 0x2d63fu}) {
        const ChannelBed bed(mask, kRate);
        EXPECT_TRUE(bed.isValid()) << mask;
        EXPECT_EQ(bed.inputChannels(), static_cast<size_t>(__builtin_popcount(mask)));
        EXPECT_EQ(bed.channels(), kBedChannelCount);
    }
    EXPECT_FALSE(ChannelBed(0, kRate).isValid());
    EXPECT_FALSE(ChannelBed(0x1, kRate).isValid());        // mono
    EXPECT_FALSE(ChannelBed(0x100003f, kRate).isValid());  // a position it doesn't know
}

// Stereo comes out exactly as it is, from both corners of each side
TEST(ChannelBedTest, StereoIsUntouched) {
    ChannelBed bed(kStereo, kRate);
    std::vector<int16_t> in;
    for (int i = -32768; i < 32768; i += 7) {
        in.push_back(static_cast<int16_t>(i));
        in.push_back(static_cast<int16_t>(-i - 1));
    }
    const size_t frames = in.size() / 2;
    std::vector<float> between(frames * 2), corners(frames * kCornerCount);
    bed.gather(in.data(), between.data(), frames);
    bed.toCorners(between.data(), corners.data(), frames);
    std::vector<int16_t> out(corners.size());
    toInt16(corners.data(), out.data(), out.size());
    for (size_t i = 0; i < frames; i++) {
        ASSERT_EQ(out[4 * i + kTopLeft], in[2 * i]);
        ASSERT_EQ(out[4 * i + kBottomLeft], in[2 * i]);
        ASSERT_EQ(out[4 * i + kTopRight], in[2 * i + 1]);
        ASSERT_EQ(out[4 * i + kBottomRight], in[2 * i + 1]);
    }
}

// The front at the top, the surround at the bottom, the centre everywhere
TEST(ChannelBedTest, ChannelsHaveTheirCorners) {
    constexpr float kHz = 3000;
    const Corner places[] = {kTopLeft, kTopRight, kTopLeft, kTopLeft, kBottomLeft, kBottomRight};
    for (uint32_t mask : {k5Point1, k5Point1Side}) {
        for (size_t channel : {0, 1, 4, 5}) {
            const std::vector<float> levels = corners(mask, channel, kHz);
            for (size_t c = 0; c < kCornerCount; c++) {
                if (c == places[channel]) {
                    EXPECT_NEAR(levels[c], 1, 0.05f) << channel;
                } else {
                    EXPECT_LT(levels[c], 0.1f) << channel << " at " << c;
                }
            }
        }
        for (float level : corners(mask, 2, kHz)) EXPECT_NEAR(level, kHalfPower, 0.01f);
    }
    // The backs and the sides share the bottom
    for (size_t channel : {4, 6}) {
        EXPECT_NEAR(corners(k7Point1, channel, kHz)[kBottomLeft], kHalfPower, 0.05f);
    }
}

// A side's lows come from both of its corners, as with stereo
TEST(ChannelBedTest, LowsComeFromBothCorners) {
    const std::vector<float> front = corners(k5Point1, 0, 60);
    EXPECT_NEAR(front[kTopLeft], 1, 0.02f);
    EXPECT_GT(front[kBottomLeft], 0.9f);
    EXPECT_LT(front[kTopRight] + front[kBottomRight], 0.01f);
    const std::vector<float> surround = corners(k5Point1, 5, 60);
    EXPECT_GT(surround[kTopRight], 0.9f);
}

TEST(ChannelBedTest, VolumesGlide) {
    ChannelBed bed(k5Point1, kRate);
    bed.setVolumes({0, 0, 0, 0, 0, 0});
    bed.reset();
    constexpr size_t kFrames = 960;
    const std::vector<float> in(kFrames * 6, 0.5f);
    std::vector<float> out(kFrames * kBedChannelCount);
    bed.gather(in.data(), out.data(), kFrames);
    for (float sample : out) EXPECT_EQ(sample, 0);

    // Each channel to its own, without a step
    bed.setVolumes({1, 0.5f, 0, 0, 0.25f, 0});
    bed.gather(in.data(), out.data(), kFrames);
    for (size_t i = 1; i < kFrames; i++) {
        EXPECT_LT(out[i * kBedChannelCount] - out[(i - 1) * kBedChannelCount], 0.002f);
    }
    const float* last = &out[(kFrames - 1) * kBedChannelCount];
    EXPECT_NEAR(last[kBedLeft], 0.5f, 1e-4f);
    EXPECT_NEAR(last[kBedRight], 0.25f, 1e-4f);
    EXPECT_EQ(last[kBedCentre], 0);
    EXPECT_NEAR(last[kBedSurroundLeft], 0.125f, 1e-4f);
}

TEST(ChannelBedTest, ConversionHoldsToWhatFits) {
    const std::vector<float> in = {0, 1, -1, 1.7f, -3, 0.5f};
    std::vector<int16_t> out(in.size());
    toInt16(in.data(), out.data(), in.size());
    EXPECT_EQ(out, (std::vector<int16_t>{0, 32767, -32768, 32767, -32768, 16384}));

    std::vector<uint8_t> out24(in.size() * 3);
    toInt24(in.data(), out24.data(), in.size());
    EXPECT_EQ(out24, (std::vector<uint8_t>{0, 0, 0, 0xff, 0xff, 0x7f, 0, 0, 0x80,  //
                                           0xff, 0xff, 0x7f, 0, 0, 0x80, 0, 0, 0x40}));
    std::vector<int32_t> out24In32(in.size());
    toInt24(in.data(), out24In32.data(), in.size());
    EXPECT_EQ(out24In32, (std::vector<int32_t>{0, (1 << 23) - 1, -(1 << 23), (1 << 23) - 1,
                                               -(1 << 23), 1 << 22}));

    std::vector<int32_t> out32(in.size());
    toInt32(in.data(), out32.data(), in.size());
    EXPECT_EQ(out32, (std::vector<int32_t>{0, INT32_MAX - 127, INT32_MIN, INT32_MAX - 127,
                                           INT32_MIN, 1 << 30}));
}

// A float has room for every 24-bit sample
TEST(ChannelBedTest, ConversionOf24BitsIsExact) {
    std::vector<uint8_t> in24;
    std::vector<int32_t> in32;
    for (int32_t sample = -(1 << 23); sample < 1 << 23; sample += 997) {
        for (int shift : {0, 8, 16}) in24.push_back(static_cast<uint8_t>(sample >> shift));
        in32.push_back(sample * 256);
    }
    std::vector<float> from24(in32.size()), from32(in32.size());
    toFloat24(in24.data(), from24.data(), from24.size());
    toFloat(in32.data(), from32.data(), from32.size());
    EXPECT_EQ(from24, from32);
    EXPECT_EQ(from24.front(), -1);

    std::vector<uint8_t> out24(in24.size());
    std::vector<int32_t> out32(in32.size());
    toInt24(from24.data(), out24.data(), from24.size());
    toInt32(from32.data(), out32.data(), from32.size());
    EXPECT_EQ(out24, in24);
    EXPECT_EQ(out32, in32);
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
