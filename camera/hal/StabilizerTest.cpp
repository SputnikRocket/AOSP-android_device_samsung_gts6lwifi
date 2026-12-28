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

#include "Stabilizer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>

namespace gts6lwifi {

namespace {

constexpr Size kFrame = {2096, 1184};
constexpr float kFocalLength = 1572;
constexpr Rect kCrop = {0, 2.5f, 2096, 1179};
constexpr int64_t kFrameNs = 33'333'333;
constexpr int64_t kSampleNs = 5'000'000;
constexpr float kLineNs = 20'000;

using Rates = std::function<Vector(float seconds)>;

Motion motionUntil(int64_t endNs, const Rates& rates) {
    Motion motion;
    for (int64_t ns = 0; ns <= endNs; ns += kSampleNs) {
        motion.add(ns, rates(static_cast<float>(ns) / 1e9f));
    }
    return motion;
}

// Where a fixed point far away is in the frame
Point project(const Vector& point, const Motion& motion, int64_t firstLineNs) {
    Point pixel = {0, kFrame.height / 2.0f};
    for (int i = 0; i < 4; i++) {
        const auto camera =
                motion.at(firstLineNs + static_cast<int64_t>(pixel.y * kLineNs)).value();
        const Vector seen = camera.inverse().apply(point);
        pixel = {seen[0] / seen[2] * kFocalLength + kFrame.width / 2.0f,
                 seen[1] / seen[2] * kFocalLength + kFrame.height / 2.0f};
    }
    return pixel;
}

// Where the picture shows a pixel of the frame, from 0 to 1
Point findInPicture(const Point& pixel, const Warp& warp) {
    const auto sourceOf = [&](const Point& place) {
        const float column = std::clamp(place.x, 0.0f, 0.9999f) * Warp::kColumns;
        const float row = std::clamp(place.y, 0.0f, 0.9999f) * Warp::kRows;
        const int c = static_cast<int>(column);
        const int r = static_cast<int>(row);
        const float x = column - static_cast<float>(c);
        const float y = row - static_cast<float>(r);
        const auto mix = [&](float Point::*axis) {
            return (warp.at(c, r).*axis * (1 - x) + warp.at(c + 1, r).*axis * x) * (1 - y) +
                   (warp.at(c, r + 1).*axis * (1 - x) + warp.at(c + 1, r + 1).*axis * x) * y;
        };
        return Point{mix(&Point::x), mix(&Point::y)};
    };
    Point place = {0.5f, 0.5f};
    for (int i = 0; i < 20; i++) {
        const Point source = sourceOf(place);
        place.x += (pixel.x - source.x) / kFrame.width;
        place.y += (pixel.y - source.y) / kFrame.height;
    }
    return place;
}

}  // namespace

TEST(MotionTest, AddsUpTheRates) {
    // A quarter turn in a second
    const Motion motion = motionUntil(
            1'000'000'000, [](float) { return Vector{0, std::numbers::pi_v<float> / 2, 0}; });
    EXPECT_FALSE(motion.at(-1).has_value());
    EXPECT_FALSE(motion.at(2'000'000'000).has_value());
    const auto start = motion.at(0);
    const auto end = motion.at(1'000'000'000);
    ASSERT_TRUE(start && end);
    EXPECT_NEAR((start->inverse() * *end).angle(), std::numbers::pi_v<float> / 2, 1e-3f);
    // Turned to the right (y is down): what is ahead now was to the right
    const Vector ahead = (start->inverse() * *end).apply({0, 0, 1});
    EXPECT_NEAR(ahead[0], 1, 1e-3f);
    // A little beyond the last sample
    const auto later = motion.at(1'010'000'000);
    ASSERT_TRUE(later);
    EXPECT_NEAR((end->inverse() * *later).angle(), std::numbers::pi_v<float> / 200, 1e-4f);
}

TEST(MotionTest, BeginsAnewAfterAGap) {
    Motion motion;
    motion.add(0, {});
    motion.add(5'000'000, {});
    motion.add(500'000'000, {});
    EXPECT_FALSE(motion.at(2'000'000).has_value());
    EXPECT_TRUE(motion.at(500'000'000).has_value());
}

TEST(ImageAxesTest, FollowTheCameras) {
    const auto expect = [](const Vector& actual, const Vector& expected) {
        for (size_t i = 0; i < actual.size(); i++) EXPECT_NEAR(actual[i], expected[i], 1e-5f);
    };
    // The tablet's right, top and front
    expect(toImageAxes({1, 0, 0}, false, 0), {1, 0, 0});
    expect(toImageAxes({0, 1, 0}, false, 0), {0, -1, 0});
    expect(toImageAxes({0, 0, 1}, false, 0), {0, 0, -1});
    expect(toImageAxes({1, 0, 0}, true, 0), {-1, 0, 0});
    expect(toImageAxes({0, 1, 0}, true, 0), {0, -1, 0});
    expect(toImageAxes({0, 0, 1}, true, 0), {0, 0, 1});
    // An image that has to be turned clockwise has the tablet's top on its left
    expect(toImageAxes({0, 1, 0}, false, 90), {-1, 0, 0});
    expect(toImageAxes({1, 0, 0}, false, 90), {0, -1, 0});
}

TEST(StabilizerTest, ShowsTheMiddleWithoutMotion) {
    Stabilizer stabilizer(kFrame, kFocalLength);
    stabilizer.nextFrame({}, {0, kLineNs}, std::array{kCrop});
    const Warp warp = stabilizer.warp(kCrop);
    const Rect shown = Stabilizer::shownPart(kCrop);
    EXPECT_NEAR(shown.width, kCrop.width * Stabilizer::kFieldOfView, 0.01f);
    EXPECT_NEAR(warp.at(0, 0).x, shown.left, 0.01f);
    EXPECT_NEAR(warp.at(0, 0).y, shown.top, 0.01f);
    EXPECT_NEAR(warp.at(Warp::kColumns, Warp::kRows).x, shown.left + shown.width, 0.01f);
    EXPECT_NEAR(warp.at(Warp::kColumns, Warp::kRows).y, shown.top + shown.height, 0.01f);
}

TEST(StabilizerTest, HoldsTheSceneStill) {
    // About a degree to each side, 1.5 and 6 times a second, around all axes
    const Motion motion = motionUntil(1'000'000'000, [](float t) {
        const float slow = 0.12f * std::cos(2 * std::numbers::pi_v<float> * 1.5f * t);
        const float fast = 0.15f * std::cos(2 * std::numbers::pi_v<float> * 6 * t);
        return Vector{slow + fast, slow - fast, fast};
    });
    // Points at the picture's corners and middle, which the camera sees at first
    for (const Point& place : {Point{0, 0}, Point{-0.4f, -0.2f}, Point{0.4f, 0.2f}}) {
        const Vector point = motion.at(0)->apply({place.x, place.y, 1});
        Stabilizer stabilizer(kFrame, kFocalLength);
        float moved = 0;
        float shaken = 0;
        Point lastShown;
        Point lastPixel;
        for (int i = 0; i < 28; i++) {
            const int64_t start = i * kFrameNs;
            stabilizer.nextFrame(motion, {start, kLineNs}, std::array{kCrop});
            const Point pixel = project(point, motion, start);
            Point shown = findInPicture(pixel, stabilizer.warp(kCrop));
            shown = {shown.x * kFrame.width * Stabilizer::kFieldOfView,
                     shown.y * kFrame.height * Stabilizer::kFieldOfView};
            if (i > 0) {
                moved = std::max(moved, std::hypot(shown.x - lastShown.x, shown.y - lastShown.y));
                shaken = std::max(shaken, std::hypot(pixel.x - lastPixel.x, pixel.y - lastPixel.y));
            }
            lastShown = shown;
            lastPixel = pixel;
        }
        EXPECT_GT(shaken, 8);
        EXPECT_LT(moved, shaken / 8);
    }
}

TEST(StabilizerTest, KeepsLinesStraight) {
    // Turning to the right moves the lower lines farther than the upper ones
    const Motion motion = motionUntil(200'000'000, [](float) { return Vector{0, 0.5f, 0}; });
    Stabilizer stabilizer(kFrame, kFocalLength);
    stabilizer.nextFrame(motion, {100'000'000, kLineNs}, std::array{kCrop});
    const Warp warp = stabilizer.warp(kCrop);
    // A post straight ahead, from the frame's top to its bottom
    const Rotation camera = motion.at(100'000'000 + 592 * 20'000).value();
    float left = 1;
    float right = 0;
    for (const float y : {-0.3f, 0.0f, 0.3f}) {
        const Point pixel = project(camera.apply({0, y, 1}), motion, 100'000'000);
        const Point shown = findInPicture(pixel, warp);
        left = std::min(left, shown.x);
        right = std::max(right, shown.x);
    }
    EXPECT_LT((right - left) * kFrame.width, 1);
}

TEST(StabilizerTest, StaysWithinTheFrame) {
    // Faster than it can hold: it has to follow
    const Motion motion = motionUntil(
            1'000'000'000, [](float t) { return Vector{t < 0.5f ? 1.0f : -2.0f, 1.5f, 0.5f}; });
    Stabilizer stabilizer(kFrame, kFocalLength);
    for (int i = 0; i < 28; i++) {
        stabilizer.nextFrame(motion, {i * kFrameNs, kLineNs}, std::array{kCrop});
        const Warp warp = stabilizer.warp(kCrop);
        for (const Point& node : warp.nodes) {
            // Its edges are curved a little between the places that are checked
            EXPECT_GE(node.x, -1);
            EXPECT_GE(node.y, -1);
            EXPECT_LE(node.x, kFrame.width + 1);
            EXPECT_LE(node.y, kFrame.height + 1);
        }
    }
}

}  // namespace gts6lwifi
