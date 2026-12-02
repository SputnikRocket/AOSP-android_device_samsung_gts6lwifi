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

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace aidl::android::hardware::audio::core::gts6lwifi {

// The screen's rotation from the tablet's natural (landscape) orientation:
// the rotation of the drawn image, as Android reports it.
enum class Rotation { kDeg0, kDeg90, kDeg180, kDeg270 };

// The speakers, in the order of the sound card's channels
constexpr size_t kSpeakerCount = 4;

constexpr uint8_t kLeft = 0;
constexpr uint8_t kRight = 1;

// For each speaker, the stereo channel it plays: kLeft or kRight
using Routing = std::array<uint8_t, kSpeakerCount>;

Routing routingFor(Rotation rotation);

// Maps stereo onto the speakers. A new routing fades in, so that turning
// the screen doesn't click.
class SpeakerRouter {
  public:
    static constexpr size_t kFadeFrames = 480;  // 10 ms at 48 kHz

    explicit SpeakerRouter(Routing routing) : mRouting(routing) {}

    // From interleaved stereo frames to interleaved speaker frames
    void route(const int16_t* stereo, int16_t* speakers, size_t frameCount, Routing routing);

  private:
    Routing mRouting;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
