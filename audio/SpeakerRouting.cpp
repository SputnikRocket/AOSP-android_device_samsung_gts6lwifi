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
 * edges. As the screen is turned, each plays the corner of the screen it is at
 * then: the speakers on the left play what is on the left, and so for the top
 * and the bottom. Samsung's software does the same with the left and the
 * right, in the ADSP (its "SoundBooster" post-processing module, which takes
 * the rotation from the HAL).
 */

#include "SpeakerRouting.h"

#include <algorithm>

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// Where each speaker is, in the order of the sound card's channels, with the
// tablet in its natural orientation here: landscape, as the panel is scanned
// out.
//
// Samsung names them front and rear, left and right: FL, FR, RL and RR, in
// the stock firmware's natural orientation, which is portrait: the panel
// turned a quarter clockwise (its ro.surface_flinger.primary_display_orientation
// is ORIENTATION_270). Its amplifiers' calibration suffixes (FL "_b", FR "_br",
// RL none, RR "_r") put the front ones at the bottom of the portrait tablet
// and the right ones on its right, and so does the table of TDM slots that
// LineageOS's audio HAL wrapper for this tablet uses without Samsung's
// effect: for each rotation, the speakers that take the left channel.
// Turned to this landscape, a quarter counter-clockwise, the portrait bottom
// is the right end, and the portrait right the top edge.
//
// The tablet agrees: with only FL and RL playing (RL on FR's slot), FL's
// channel came from the bottom right and FR's from the bottom left, in every
// rotation.
constexpr Routing kNatural = {
        kBottomRight,  // FL
        kTopRight,     // FR
        kBottomLeft,   // RL
        kTopLeft,      // RR
};

// Where each corner, from kTopLeft on, is after a quarter turn. Android's
// rotation is that of the drawn image, the opposite of the tablet's: at 90
// degrees, the tablet is turned a quarter counter-clockwise, so that its top
// edge is on the left.
constexpr std::array<Corner, kCornerCount> kQuarterTurn = {kBottomLeft, kTopLeft, kBottomRight,
                                                           kTopRight};

}  // namespace

Routing routingFor(Rotation rotation) {
    Routing routing = kNatural;
    for (int turns = static_cast<int>(rotation); turns > 0; turns--) {
        for (Corner& corner : routing) corner = kQuarterTurn[corner];
    }
    return routing;
}

void SpeakerRouter::route(const float* corners, float* speakers, size_t frameCount,
                          Routing routing) {
    const size_t fadeFrames = routing != mRouting ? std::min(frameCount, kFadeFrames) : 0;
    for (size_t frame = 0; frame < frameCount; frame++, corners += kCornerCount) {
        for (size_t speaker = 0; speaker < kSpeakerCount; speaker++) {
            float sample = corners[routing[speaker]];
            if (frame < fadeFrames) {
                const float previous = corners[mRouting[speaker]];
                sample = previous + (sample - previous) * static_cast<float>(frame) /
                                            static_cast<float>(fadeFrames);
            }
            *speakers++ = sample;
        }
    }
    mRouting = routing;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
