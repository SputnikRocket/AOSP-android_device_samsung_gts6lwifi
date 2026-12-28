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

#include "Geometry.h"

namespace gts6lwifi {

namespace {

constexpr Size kArray = {4192, 3120};

void expectRect(const Rect& rect, float left, float top, float width, float height) {
    EXPECT_FLOAT_EQ(rect.left, left);
    EXPECT_FLOAT_EQ(rect.top, top);
    EXPECT_FLOAT_EQ(rect.width, width);
    EXPECT_FLOAT_EQ(rect.height, height);
}

}  // namespace

TEST(GeometryTest, CropsToTheAspectRatioInTheMiddle) {
    expectRect(cropToAspect({0, 0, 400, 300}, {1600, 900}), 0, 37.5f, 400, 225);
    expectRect(cropToAspect({100, 100, 400, 300}, {500, 500}), 150, 100, 300, 300);
}

TEST(GeometryTest, KeepsTheCropRegionInTheMiddle) {
    expectRect(centerCropRegion({0, 0, 2096, 1560}, kArray, 4), 1048, 780, 2096, 1560);
}

TEST(GeometryTest, LimitsTheCropRegion) {
    expectRect(centerCropRegion({0, 0, 10, 10}, kArray, 4), 1572, 1170, 1048, 780);
    expectRect(centerCropRegion({0, 0, 9999, 9999}, kArray, 4), 0, 0, 4192, 3120);
}

TEST(GeometryTest, FindsTheCropInABinnedFrame) {
    // The mode shows 2368 of the 3120 lines, at half the size
    expectRect(activeArrayToFrame({0, 376, 4192, 2368}, kArray, {2096, 1184}), 0, 0, 2096, 1184);
}

TEST(GeometryTest, FindsWhatRectanglesHaveInCommon) {
    expectRect(intersect({0, 0, 400, 300}, {100, 200, 400, 300}), 100, 200, 300, 100);
    const Rect none = intersect({0, 0, 100, 100}, {200, 0, 100, 100});
    EXPECT_FLOAT_EQ(none.width, 0);
}

TEST(GeometryTest, GivesTheShadingOfTheActiveArray) {
    constexpr Size kGrid = {2, 5};
    // The gains grow evenly from 1 to 3 over the frame's height
    std::vector<float> map;
    for (int y = 0; y < kGrid.height; y++) {
        map.insert(map.end(), 8, 1 + 0.5f * static_cast<float>(y));
    }
    // The same field of view
    EXPECT_EQ(frameToActiveArray(map, kGrid, {400, 300}, {200, 150}), map);

    // A frame of half of the array's height: from a quarter to three quarters
    const std::vector<float> whole = frameToActiveArray(map, kGrid, {400, 300}, {400, 150});
    ASSERT_EQ(whole.size(), map.size());
    const float expected[] = {1, 1, 2, 3, 3};
    for (int y = 0; y < kGrid.height; y++) {
        for (int i = 0; i < 8; i++) EXPECT_NEAR(whole[y * 8 + i], expected[y], 0.001f);
    }
}

}  // namespace gts6lwifi
