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

/*
 * The tablet has four speakers, two at each end: at the corners of its short
 * edges. As the screen is turned, the speakers on the side of the screen that
 * is on the left play the left channel, the others the right channel.
 * Samsung's software does the same, in the ADSP (its "SoundBooster"
 * post-processing module, which takes the rotation from the HAL).
 */

#include "SpeakerRouting.h"

#include <algorithm>

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// Where each speaker is, in the order of the sound card's channels, with the
// tablet in its natural orientation (landscape, the front camera at the top).
// Samsung names them front and rear, left and right: FL, FR, RL and RR. Its
// amplifiers' calibration suffixes (FL "_b", FR "_br", RL none, RR "_r") put
// the front ones at the bottom and the right ones on the right. Still to be
// checked on the tablet, a speaker at a time.
enum class Corner { kTopLeft, kTopRight, kBottomLeft, kBottomRight };
constexpr std::array<Corner, kSpeakerCount> kSpeakers = {
        Corner::kBottomLeft,   // FL
        Corner::kBottomRight,  // FR
        Corner::kTopLeft,      // RL
        Corner::kTopRight,     // RR
};

// Whether the speaker in this corner is on the left, as the user sees the
// screen. Android's rotation is that of the drawn image, the opposite of the
// tablet's: at 90 degrees, the tablet is turned a quarter counter-clockwise,
// and its top edge is on the left.
bool isOnLeft(Corner corner, Rotation rotation) {
    const bool left = corner == Corner::kTopLeft || corner == Corner::kBottomLeft;
    const bool top = corner == Corner::kTopLeft || corner == Corner::kTopRight;
    switch (rotation) {
        case Rotation::kDeg90:
            return top;
        case Rotation::kDeg180:
            return !left;
        case Rotation::kDeg270:
            return !top;
        case Rotation::kDeg0:
        default:
            return left;
    }
}

}  // namespace

Routing routingFor(Rotation rotation) {
    Routing routing;
    for (size_t i = 0; i < kSpeakerCount; i++) {
        routing[i] = isOnLeft(kSpeakers[i], rotation) ? kLeft : kRight;
    }
    return routing;
}

void SpeakerRouter::route(const int16_t* stereo, int16_t* speakers, size_t frameCount,
                          Routing routing) {
    const size_t fadeFrames = routing != mRouting ? std::min(frameCount, kFadeFrames) : 0;
    for (size_t frame = 0; frame < frameCount; frame++, stereo += 2) {
        for (size_t speaker = 0; speaker < kSpeakerCount; speaker++) {
            int32_t sample = stereo[routing[speaker]];
            if (frame < fadeFrames) {
                const int32_t previous = stereo[mRouting[speaker]];
                const auto weight = static_cast<int32_t>(frame);
                const auto total = static_cast<int32_t>(fadeFrames);
                sample = (previous * (total - weight) + sample * weight) / total;
            }
            *speakers++ = static_cast<int16_t>(sample);
        }
    }
    mRouting = routing;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
