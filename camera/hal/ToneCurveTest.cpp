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

#include <gtest/gtest.h>

#include <cmath>
#include <initializer_list>
#include <vector>

#include "ToneCurve.h"

namespace gts6lwifi {

namespace {

// An entry of the curve, and its linear value
constexpr size_t kEntry = 128;
const float kLinear = std::pow(128 / 255.0f, 2.2f);

CameraMetadata settingsOf(uint8_t mode) {
    CameraMetadata settings;
    settings.update(ANDROID_TONEMAP_MODE, &mode, 1);
    return settings;
}

void setCurve(CameraMetadata* settings, uint32_t tag, std::initializer_list<float> points) {
    const std::vector<float> values(points);
    settings->update(tag, values.data(), values.size());
}

}  // namespace

TEST(ToneCurveTest, KeepsTheDefault) {
    EXPECT_FALSE(toneCurveOf({}));
    EXPECT_FALSE(toneCurveOf(settingsOf(ANDROID_TONEMAP_MODE_FAST)));
    EXPECT_FALSE(toneCurveOf(settingsOf(ANDROID_TONEMAP_MODE_HIGH_QUALITY)));
}

TEST(ToneCurveTest, InterpolatesEachChannelsPoints) {
    CameraMetadata settings = settingsOf(ANDROID_TONEMAP_MODE_CONTRAST_CURVE);
    setCurve(&settings, ANDROID_TONEMAP_CURVE_RED, {0, 0, 1, 1});
    setCurve(&settings, ANDROID_TONEMAP_CURVE_GREEN, {0, 1, 1, 0});
    EXPECT_FALSE(toneCurveOf(settings)) << "without a curve for blue";

    // Constant outside of its points
    setCurve(&settings, ANDROID_TONEMAP_CURVE_BLUE, {0.5f, 0.2f, 0.6f, 0.8f});
    const auto curve = toneCurveOf(settings);
    ASSERT_TRUE(curve);
    EXPECT_NEAR((*curve)[kEntry][0], kLinear, 0.001f);
    EXPECT_NEAR((*curve)[kEntry][1], 1 - kLinear, 0.001f);
    EXPECT_FLOAT_EQ((*curve)[kEntry][2], 0.2f);
    EXPECT_FLOAT_EQ(curve->back()[2], 0.8f);
}

TEST(ToneCurveTest, AppliesGammaAndPresets) {
    CameraMetadata settings = settingsOf(ANDROID_TONEMAP_MODE_GAMMA_VALUE);
    const float gamma = 1;
    settings.update(ANDROID_TONEMAP_GAMMA, &gamma, 1);
    auto curve = toneCurveOf(settings);
    ASSERT_TRUE(curve);
    EXPECT_NEAR((*curve)[kEntry][0], kLinear, 0.001f);

    settings = settingsOf(ANDROID_TONEMAP_MODE_PRESET_CURVE);
    uint8_t preset = ANDROID_TONEMAP_PRESET_CURVE_SRGB;
    settings.update(ANDROID_TONEMAP_PRESET_CURVE, &preset, 1);
    curve = toneCurveOf(settings);
    ASSERT_TRUE(curve);
    EXPECT_NEAR((*curve)[kEntry][0], 0.505f, 0.005f);
    EXPECT_NEAR(curve->front()[0], 0, 0.001f);
    EXPECT_NEAR(curve->back()[0], 1, 0.001f);

    preset = ANDROID_TONEMAP_PRESET_CURVE_REC709;
    settings.update(ANDROID_TONEMAP_PRESET_CURVE, &preset, 1);
    curve = toneCurveOf(settings);
    ASSERT_TRUE(curve);
    EXPECT_NEAR((*curve)[kEntry][0], 0.456f, 0.005f);
}

}  // namespace gts6lwifi
