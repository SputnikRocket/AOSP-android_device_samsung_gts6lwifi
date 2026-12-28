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

#include "DngColors.h"

namespace gts6lwifi {

namespace {

constexpr LightTuning kTuning = {
        {2.0f, 1.5f},
        {1.6f, -0.5f, -0.1f, -0.3f, 1.5f, -0.2f, 0.0f, -0.8f, 1.8f},
};
constexpr std::array<float, 3> kWhiteA = {1.0985f, 1.0f, 0.3558f};

std::array<float, 3> apply(const Matrix& matrix, const std::array<float, 3>& color) {
    std::array<float, 3> result = {};
    for (size_t i = 0; i < matrix.size(); i++) result[i / 3] += matrix[i] * color[i % 3];
    return result;
}

void expectNear(const std::array<float, 3>& actual, const std::array<float, 3>& expected) {
    for (size_t i = 0; i < actual.size(); i++) EXPECT_NEAR(actual[i], expected[i], 0.001f) << i;
}

}  // namespace

TEST(DngColorsTest, TurnsTheLightsWhiteToTheSensors) {
    const DngColors colors = dngColors(kTuning, kWhiteA);
    expectNear(apply(colors.colorTransform, kWhiteA), {1 / 2.0f, 1, 1 / 1.5f});
}

TEST(DngColorsTest, TurnsNeutralToD50) {
    const DngColors colors = dngColors(kTuning, kWhiteA);
    expectNear(apply(colors.forwardMatrix, {1, 1, 1}), {0.9642f, 1, 0.8251f});
}

}  // namespace gts6lwifi
