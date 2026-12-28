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

#include "DisplayFormats.h"

#include <string>

#include <gtest/gtest.h>

namespace aidl::android::hardware::audio::core::gts6lwifi {
namespace {

struct Sad {
    uint8_t formatAndChannels, rates, bits;
};

std::vector<uint8_t> makeEld(const std::string& name, uint8_t speakers,
                             const std::vector<Sad>& sads) {
    std::vector<uint8_t> eld(20, 0);
    eld[4] = static_cast<uint8_t>(0x60 | name.size());
    eld[5] = static_cast<uint8_t>(sads.size() << 4);
    eld[7] = speakers;
    eld.insert(eld.end(), name.begin(), name.end());
    for (const Sad& sad : sads) eld.insert(eld.end(), {sad.formatAndChannels, sad.rates, sad.bits});
    eld.resize(128, 0);
    return eld;
}

constexpr uint8_t lpcm(int channels) {
    return static_cast<uint8_t>(1 << 3 | (channels - 1));
}

const DisplayFormat kBasic = {2, 16, {48000}};

TEST(DisplayFormatsTest, HasStereoWithoutEld) {
    EXPECT_EQ(parseDisplayFormats({}), std::vector{kBasic});
    EXPECT_EQ(parseDisplayFormats(std::vector<uint8_t>(128, 0)), std::vector{kBasic});
}

TEST(DisplayFormatsTest, ReadsMonitor) {
    const auto formats = parseDisplayFormats(makeEld("MONITOR", 0x01, {{lpcm(2), 0x07, 0x07}}));
    const std::vector<DisplayFormat> expected = {{2, 16, {32000, 44100, 48000}},
                                                 {2, 24, {32000, 44100, 48000}}};
    EXPECT_EQ(formats, expected);
}

// Dolby Digital in the first descriptor, which isn't for uncompressed sound
TEST(DisplayFormatsTest, ReadsReceiver) {
    const auto formats = parseDisplayFormats(makeEld(
            "AVR", 0x4f, {{2 << 3 | 5, 0x07, 80}, {lpcm(2), 0x7f, 0x07}, {lpcm(8), 0x14, 0x05}}));
    const std::vector<int> all = {32000, 44100, 48000, 88200, 96000, 176400, 192000};
    const std::vector<DisplayFormat> expected = {
            {2, 16, all},
            {2, 24, all},
            {6, 16, {48000, 96000}},
            {6, 24, {48000, 96000}},
            {8, 16, {48000, 96000}},
            {8, 24, {48000, 96000}},
    };
    EXPECT_EQ(formats, expected);
}

// Eight channels, but speakers for 5.1 only
TEST(DisplayFormatsTest, KeepsToTheSpeakers) {
    const auto formats = parseDisplayFormats(makeEld("", 0x0f, {{lpcm(8), 0x04, 0x01}}));
    const std::vector<DisplayFormat> expected = {kBasic, {6, 16, {48000}}};
    EXPECT_EQ(formats, expected);
}

TEST(DisplayFormatsTest, StopsAtTheEnd) {
    std::vector<uint8_t> eld = makeEld("NAME", 0x01, {{lpcm(2), 0x7f, 0x07}});
    eld[5] = 0xf0;
    for (size_t size = 0; size <= eld.size(); size++) {
        const auto formats = parseDisplayFormats({eld.begin(), eld.begin() + size});
        ASSERT_FALSE(formats.empty());
        EXPECT_EQ(formats[0].channels, 2);
    }
}

TEST(DisplayFormatsTest, OrdersChannels) {
    const std::string android = "LRCSbdsz";  // back b and d, side s and z
    std::string adsp;
    for (int i = 0; i < 8; i++) adsp += android[displayChannelOrder(8)[i]];
    EXPECT_EQ(adsp, "LRSCszbd");
    EXPECT_EQ(displayChannelOrder(6)[2], 3u);
    EXPECT_EQ(displayChannelOrder(2)[1], 1u);
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
