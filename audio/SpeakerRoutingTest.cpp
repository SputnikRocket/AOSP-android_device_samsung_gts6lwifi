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

#include "SpeakerRouting.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include <gtest/gtest.h>

namespace aidl::android::hardware::audio::core::gts6lwifi {
namespace {

// The speakers' channels: FL, FR, RL, RR
constexpr Routing kLandscape = {kBottomRight, kTopRight, kBottomLeft, kTopLeft};
constexpr Routing kPortrait = {kTopRight, kTopLeft, kBottomRight, kBottomLeft};
constexpr Routing kLandscapeFlipped = {kTopLeft, kBottomLeft, kTopRight, kBottomRight};
constexpr Routing kPortraitFlipped = {kBottomLeft, kBottomRight, kTopLeft, kTopRight};

TEST(SpeakerRoutingTest, Rotations) {
    // Natural orientation: the front speakers are at the right end
    EXPECT_EQ(routingFor(Rotation::kDeg0), kLandscape);
    // Turned counter-clockwise: the top edge (FR, RR) is on the left, and the
    // right end (FL, FR) at the top
    EXPECT_EQ(routingFor(Rotation::kDeg90), kPortrait);
    EXPECT_EQ(routingFor(Rotation::kDeg180), kLandscapeFlipped);
    // Turned clockwise: the bottom edge (FL, RL) is on the left. This is the
    // stock firmware's natural orientation, where Samsung's names hold: the
    // left speakers are on the left, and the front ones at the bottom.
    EXPECT_EQ(routingFor(Rotation::kDeg270), kPortraitFlipped);
}

TEST(SpeakerRoutingTest, OneSpeakerAtEachCorner) {
    for (Rotation rotation :
         {Rotation::kDeg0, Rotation::kDeg90, Rotation::kDeg180, Rotation::kDeg270}) {
        Routing routing = routingFor(rotation);
        std::sort(routing.begin(), routing.end());
        EXPECT_EQ(routing, (Routing{kTopLeft, kTopRight, kBottomLeft, kBottomRight}));
    }
}

TEST(SpeakerRoutingTest, Route) {
    // Top left, top right, bottom left, bottom right
    const std::vector<float> corners = {0.1f, 0.2f, 0.3f, 0.4f, -0.5f, -0.6f, -0.7f, -0.8f};
    std::vector<float> speakers(2 * kSpeakerCount);
    SpeakerRouter router(kLandscape);
    router.route(corners.data(), speakers.data(), 2, kLandscape);
    EXPECT_EQ(speakers, (std::vector<float>{0.4f, 0.2f, 0.3f, 0.1f, -0.8f, -0.6f, -0.7f, -0.5f}));
}

TEST(SpeakerRoutingTest, FadesToNewRouting) {
    constexpr size_t kFrames = 2 * SpeakerRouter::kFadeFrames;
    constexpr std::array<float, kCornerCount> kLevels = {0.9f, -0.9f, 0.3f, -0.3f};
    std::vector<float> corners;
    for (size_t i = 0; i < kFrames; i++) {
        corners.insert(corners.end(), kLevels.begin(), kLevels.end());
    }
    std::vector<float> speakers(kFrames * kSpeakerCount);
    SpeakerRouter router(kLandscape);
    router.route(corners.data(), speakers.data(), kFrames, kPortrait);

    for (size_t speaker = 0; speaker < kSpeakerCount; speaker++) {
        const float from = kLevels[kLandscape[speaker]];
        const float to = kLevels[kPortrait[speaker]];
        EXPECT_EQ(speakers[speaker], from);
        for (size_t frame = 1; frame < kFrames; frame++) {
            const float step = speakers[frame * kSpeakerCount + speaker] -
                               speakers[(frame - 1) * kSpeakerCount + speaker];
            EXPECT_LE(std::abs(step), 1.01f * std::abs(to - from) / SpeakerRouter::kFadeFrames);
            if (frame >= SpeakerRouter::kFadeFrames) {
                EXPECT_EQ(speakers[frame * kSpeakerCount + speaker], to);
            }
        }
    }

    // Once there, no more fading
    router.route(corners.data(), speakers.data(), 1, kPortrait);
    EXPECT_EQ(speakers[1], kLevels[kPortrait[1]]);
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
