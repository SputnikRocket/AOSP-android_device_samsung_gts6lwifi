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

#include <string>

#include <gtest/gtest.h>

namespace aidl::android::hardware::audio::core::gts6lwifi {
namespace {

using namespace std::string_literals;

TEST(SpeakerCalibrationTest, ParsesStocksFiles) {
    // 12 bytes, padded with NULs
    EXPECT_EQ(parseCalibrationValue("8123\0\0\0\0\0\0\0\0"s, kMaxRdc), 8123u);
    EXPECT_EQ(parseCalibrationValue("25\n"s, kMaxAmbient), 25u);
    EXPECT_EQ(parseCalibrationValue("0x1fbb"s, kMaxRdc), 0x1fbbu);
    EXPECT_EQ(parseCalibrationValue("017"s, kMaxRdc), 15u);  // octal, as kstrtoint
}

TEST(SpeakerCalibrationTest, RejectsInvalidValues) {
    EXPECT_EQ(parseCalibrationValue(""s, kMaxRdc), std::nullopt);
    EXPECT_EQ(parseCalibrationValue("\0\0\0\0"s, kMaxRdc), std::nullopt);
    EXPECT_EQ(parseCalibrationValue("-5"s, kMaxRdc), std::nullopt);
    EXPECT_EQ(parseCalibrationValue(" 5"s, kMaxRdc), std::nullopt);
    EXPECT_EQ(parseCalibrationValue("85x"s, kMaxRdc), std::nullopt);
    EXPECT_EQ(parseCalibrationValue("8580\n\n"s, kMaxRdc), std::nullopt);
    EXPECT_EQ(parseCalibrationValue("8388608"s, kMaxRdc), std::nullopt);  // 0x800000
    EXPECT_EQ(parseCalibrationValue("101"s, kMaxAmbient), std::nullopt);
    EXPECT_EQ(parseCalibrationValue("99999999999999999999"s, kMaxRdc), std::nullopt);
}

TEST(SpeakerCalibrationTest, CoefficientsAsStockWritesThem) {
    const auto coefficients = calibrationCoefficients({.rdc = 8123, .ambient = 25});
    EXPECT_STREQ(coefficients[0].name, "CAL_R");
    EXPECT_EQ(coefficients[0].value, 8123u);
    EXPECT_STREQ(coefficients[1].name, "CAL_AMBIENT");
    EXPECT_EQ(coefficients[1].value, 25u);
    EXPECT_STREQ(coefficients[2].name, "CAL_STATUS");
    EXPECT_EQ(coefficients[2].value, 1u);
    EXPECT_STREQ(coefficients[3].name, "CAL_CHECKSUM");
    EXPECT_EQ(coefficients[3].value, 8124u);
}

TEST(SpeakerCalibrationTest, DspWordsAreBigEndian) {
    EXPECT_EQ(toDspWord(0x00218c), (std::array<uint8_t, 4>{0x00, 0x00, 0x21, 0x8c}));
    EXPECT_EQ(toDspWord(0x12345678), (std::array<uint8_t, 4>{0x12, 0x34, 0x56, 0x78}));
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
