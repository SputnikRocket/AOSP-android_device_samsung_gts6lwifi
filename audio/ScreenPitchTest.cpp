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

#include <array>
#include <cmath>
#include <numbers>

#include "ScreenPitch.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {
namespace {

constexpr float kG = 9.81f;
constexpr std::array kRotations = {Rotation::kDeg0, Rotation::kDeg90, Rotation::kDeg180,
                                   Rotation::kDeg270};

// What the accelerometer has, with the tablet raised by the top of the screen
Gravity raised(float degrees, Rotation rotation) {
    const float radians = degrees * std::numbers::pi_v<float> / 180;
    const float top = kG * std::sin(radians);
    const float out = kG * std::cos(radians);
    switch (rotation) {
        case Rotation::kDeg0:
            return {0, top, out};
        case Rotation::kDeg90:
            return {top, 0, out};
        case Rotation::kDeg180:
            return {0, -top, out};
        case Rotation::kDeg270:
        default:
            return {-top, 0, out};
    }
}

TEST(ScreenPitchTest, FollowsTheTopOfTheScreen) {
    for (Rotation rotation : kRotations) {
        for (float degrees : {-60.f, 0.f, 30.f, 90.f, 150.f}) {
            const std::optional<float> pitch =
                    screenPitchDegrees(raised(degrees, rotation), rotation);
            ASSERT_TRUE(pitch.has_value());
            EXPECT_NEAR(*pitch, degrees, 0.01);
        }
    }
}

// Turned by a quarter against the screen, it stands on a side of it
TEST(ScreenPitchTest, NoneOnItsSide) {
    EXPECT_FALSE(screenPitchDegrees(raised(90, Rotation::kDeg90), Rotation::kDeg0).has_value());
    EXPECT_FALSE(screenPitchDegrees(raised(80, Rotation::kDeg0), Rotation::kDeg270).has_value());
    EXPECT_FALSE(screenPitchDegrees({0, 0, 0.5f}, Rotation::kDeg0).has_value());
    // Flat, any rotation will do
    EXPECT_NEAR(*screenPitchDegrees({0, 0, kG}, Rotation::kDeg270), 0, 0.01);
}

TEST(ScreenPitchTest, SmoothsKnocksAndFollowsMoves) {
    constexpr int64_t kPeriodNs = 200'000'000;
    GravityFilter filter;
    EXPECT_FALSE(filter.get().has_value());
    int64_t now = 5'000'000'000;
    filter.add({0, 0, kG}, now);
    ASSERT_TRUE(filter.get().has_value());
    EXPECT_EQ(filter.get()->z, kG);  // from the first event on

    filter.add({0, 5, kG}, now += kPeriodNs);
    EXPECT_LT(*screenPitchDegrees(*filter.get(), Rotation::kDeg0), 15);
    for (int i = 0; i < 10; i++) filter.add({0, kG, 0}, now += kPeriodNs);
    EXPECT_NEAR(*screenPitchDegrees(*filter.get(), Rotation::kDeg0), 90, 2);

    filter.reset();
    EXPECT_FALSE(filter.get().has_value());
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
