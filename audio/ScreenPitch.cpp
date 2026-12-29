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

#include "ScreenPitch.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

constexpr float kSmoothingSeconds = 0.4f;
// Of the accelerometer's 9.8 m/s2, how much has to be across the screen's
// horizontal axis: with less, the tablet is within 20 degrees of standing on a
// side
constexpr float kLeastAcross = 3.4f;

}  // namespace

void GravityFilter::add(const Gravity& acceleration, int64_t timestampNs) {
    if (mGravity.has_value()) {
        const float seconds = static_cast<float>(std::max<int64_t>(timestampNs - mTimestampNs, 0)) /
                              1'000'000'000;
        const float weight = 1 - std::exp(-seconds / kSmoothingSeconds);
        mGravity->x += (acceleration.x - mGravity->x) * weight;
        mGravity->y += (acceleration.y - mGravity->y) * weight;
        mGravity->z += (acceleration.z - mGravity->z) * weight;
    } else {
        mGravity = acceleration;
    }
    mTimestampNs = timestampNs;
}

std::optional<float> screenPitchDegrees(const Gravity& gravity, Rotation rotation) {
    // The top of the screen, as the image is turned: at 90 degrees, the
    // tablet's top edge is on the left, and its right one at the top
    float top = 0;
    switch (rotation) {
        case Rotation::kDeg0:
            top = gravity.y;
            break;
        case Rotation::kDeg90:
            top = gravity.x;
            break;
        case Rotation::kDeg180:
            top = -gravity.y;
            break;
        case Rotation::kDeg270:
            top = -gravity.x;
            break;
    }
    if (std::hypot(top, gravity.z) < kLeastAcross) {
        return std::nullopt;
    }
    return std::atan2(top, gravity.z) * 180 / std::numbers::pi_v<float>;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
