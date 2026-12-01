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

#include <vector>

#include <gtest/gtest.h>

namespace aidl::android::hardware::audio::core::gts6lwifi {
namespace {

// The speakers' channels: FL, FR, RL, RR
constexpr Routing kLandscape = {kLeft, kRight, kLeft, kRight};
constexpr Routing kPortrait = {kRight, kRight, kLeft, kLeft};
constexpr Routing kLandscapeFlipped = {kRight, kLeft, kRight, kLeft};
constexpr Routing kPortraitFlipped = {kLeft, kLeft, kRight, kRight};

TEST(SpeakerRoutingTest, Rotations) {
    // Natural orientation: the left end's speakers play the left channel
    EXPECT_EQ(routingFor(Rotation::kDeg0), kLandscape);
    // Turned counter-clockwise: the top edge (the rear speakers) is on the left
    EXPECT_EQ(routingFor(Rotation::kDeg90), kPortrait);
    EXPECT_EQ(routingFor(Rotation::kDeg180), kLandscapeFlipped);
    // Turned clockwise: the bottom edge (the front speakers) is on the left
    EXPECT_EQ(routingFor(Rotation::kDeg270), kPortraitFlipped);
}

TEST(SpeakerRoutingTest, TwoSpeakersEachSide) {
    for (Rotation rotation :
         {Rotation::kDeg0, Rotation::kDeg90, Rotation::kDeg180, Rotation::kDeg270}) {
        const Routing routing = routingFor(rotation);
        int left = 0;
        for (uint8_t channel : routing) left += channel == kLeft;
        EXPECT_EQ(left, 2);
    }
}

TEST(SpeakerRoutingTest, Route) {
    const std::vector<int16_t> stereo = {100, -200, 300, -400};
    std::vector<int16_t> speakers(2 * kSpeakerCount);
    SpeakerRouter router(kLandscape);
    router.route(stereo.data(), speakers.data(), 2, kLandscape);
    EXPECT_EQ(speakers, (std::vector<int16_t>{100, -200, 100, -200, 300, -400, 300, -400}));
}

TEST(SpeakerRoutingTest, FadesToNewRouting) {
    constexpr size_t kFrames = 2 * SpeakerRouter::kFadeFrames;
    constexpr int16_t kL = 10000, kR = -10000;
    std::vector<int16_t> stereo;
    for (size_t i = 0; i < kFrames; i++) {
        stereo.push_back(kL);
        stereo.push_back(kR);
    }
    std::vector<int16_t> speakers(kFrames * kSpeakerCount);
    SpeakerRouter router(kLandscape);
    router.route(stereo.data(), speakers.data(), kFrames, kPortrait);

    // FL goes from left to right, smoothly; RL stays on the left
    EXPECT_EQ(speakers[0], kL);
    int16_t previous = kL;
    for (size_t frame = 1; frame < SpeakerRouter::kFadeFrames; frame++) {
        const int16_t fl = speakers[frame * kSpeakerCount];
        EXPECT_LE(fl, previous);
        EXPECT_GE(previous - fl, 0);
        EXPECT_LE(previous - fl, 2 * (kL - kR) / int(SpeakerRouter::kFadeFrames));
        EXPECT_EQ(speakers[frame * kSpeakerCount + 2], kL);
        previous = fl;
    }
    for (size_t frame = SpeakerRouter::kFadeFrames; frame < kFrames; frame++) {
        for (size_t speaker = 0; speaker < kSpeakerCount; speaker++) {
            EXPECT_EQ(speakers[frame * kSpeakerCount + speaker],
                      kPortrait[speaker] == kLeft ? kL : kR);
        }
    }

    // Once there, no more fading
    router.route(stereo.data(), speakers.data(), 1, kPortrait);
    EXPECT_EQ(speakers[0], kR);
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
