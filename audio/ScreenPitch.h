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

#include <cstdint>
#include <optional>

#include "SpeakerRouting.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

// Which way is up, by the accelerometer, in Android's axes for the tablet in
// its natural orientation: x to the right, y to the top, and z out of the screen
struct Gravity {
    float x, y, z;
};

// Gravity from the accelerometer's events: smoothed, so that a hand that shakes
// or a knock on the table doesn't count
class GravityFilter {
  public:
    void add(const Gravity& acceleration, int64_t timestampNs);
    std::optional<Gravity> get() const { return mGravity; }
    void reset() { mGravity.reset(); }

  private:
    std::optional<Gravity> mGravity;
    int64_t mTimestampNs = 0;
};

// How far the tablet is raised from lying on its back, by the top of the screen
// as it is drawn: 0 degrees flat, 90 upright, 180 with the screen down, and
// below 0 with the top lower than the bottom. None while the tablet stands on
// a side of the screen, where that says little, or falls.
std::optional<float> screenPitchDegrees(const Gravity& gravity, Rotation rotation);

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
