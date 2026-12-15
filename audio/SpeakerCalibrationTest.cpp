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

TEST(SpeakerCalibrationTest, DspWordsRoundTrip) {
    EXPECT_EQ(fromDspWord({0x00, 0x00, 0x22, 0x5e}), 8798u);
    for (uint32_t value : {0u, 1u, 8798u, 0x7fffffu, 0xffffffffu}) {
        EXPECT_EQ(fromDspWord(toDspWord(value)), value);
    }
}

TEST(SpeakerCalibrationTest, DescribesTheStatus) {
    ProtectionStatus status;
    status.fill(0);
    status[1] = 1;                  // CSPL_STATE
    status[3] = std::nullopt;       // CSPL_OVERSIGHT_GAIN
    status[5] = 31 * 16384 + 4096;  // BDLOG_MAX_TEMP: 31.25
    status[7] = 1 << 18;            // BDLOG_MAX_EXC: 0.5
    status[9] = 3;                  // BDLOG_ABNORMAL_MUTE
    EXPECT_EQ(describeStatus(status),
              "CSPL_ENABLE 0, CSPL_STATE 1, CAL_SET_STATUS 0, CSPL_OVERSIGHT_GAIN ?, "
              "CSPL_TEMPERATURE 0, BDLOG_MAX_TEMP 31.25, BDLOG_OVER_TEMP_COUNT 0, "
              "BDLOG_MAX_EXC 0.50, BDLOG_OVER_EXC_COUNT 0, BDLOG_ABNORMAL_MUTE 3");
}

TEST(SpeakerCalibrationTest, DspWordsAreBigEndian) {
    EXPECT_EQ(toDspWord(0x00218c), (std::array<uint8_t, 4>{0x00, 0x00, 0x21, 0x8c}));
    EXPECT_EQ(toDspWord(0x12345678), (std::array<uint8_t, 4>{0x12, 0x34, 0x56, 0x78}));
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
