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
#include <cstdint>
#include <deque>
#include <optional>
#include <span>

#include "Geometry.h"

namespace gts6lwifi {

using Vector = std::array<float, 3>;

// A rotation, as a unit quaternion
struct Rotation {
    float w = 1;
    Vector v = {};

    // Around an axis, by the vector's length in radians
    static Rotation by(const Vector& vector);

    Rotation inverse() const { return {w, {-v[0], -v[1], -v[2]}}; }
    // Both, the other one first
    Rotation operator*(const Rotation& other) const;
    Vector apply(const Vector& vector) const;
    // In radians, from 0 to pi
    float angle() const;
};

// Turns a vector in the axes of Android's sensors into one in those of the images
// of a camera with this ANDROID_SENSOR_ORIENTATION: x to the right, y down, and
// z away from the camera
Vector toImageAxes(const Vector& vector, bool front, int32_t orientation);

// Goes from one rotation, at 0, to another, at 1, the short way
Rotation interpolate(const Rotation& from, const Rotation& to, float fraction);

/*
 * How the camera turned, from the gyroscope's rates. Not thread safe.
 *
 * The rates and the rotations are in the image's axes.
 */
class Motion {
  public:
    // Later than the last one, or else it is ignored
    void add(int64_t timestampNs, const Vector& radiansPerSecond);
    // From the camera's coordinates at this time to fixed ones. Returns nothing
    // if there are no samples around it.
    std::optional<Rotation> at(int64_t timestampNs) const;

  private:
    struct Sample {
        int64_t timestampNs;
        Vector rate;
        Rotation rotation;
    };
    std::deque<Sample> mSamples;  // the oldest first
};

/*
 * Video stabilisation: makes pictures as if the camera had moved smoothly, by
 * showing a smaller part of the frame, which moves against the camera's
 * rotation. Each line has its own correction, for the time at which the sensor
 * exposed it, so that pictures don't wobble either.
 */
class Stabilizer {
  public:
    // How much a picture shows, in each direction, of what it would without
    // stabilisation
    static constexpr float kFieldOfView = 0.85f;

    // When the sensor exposed a frame
    struct Exposure {
        int64_t firstLineNs = 0;  // the middle of the first line's exposure
        float lineNs = 0;         // from one line to the next
    };

    // The focal length is in pixels of the frame, whose middle is on the lens'
    // axis
    Stabilizer(Size frame, float focalLength);

    // The part of what a picture would show that it shows while nothing moves
    static Rect shownPart(const Rect& crop);

    // Follows the camera to the next frame. The parts of it that pictures would
    // show without stabilisation limit how far their pictures can be from it.
    void nextFrame(const Motion& motion, const Exposure& exposure, std::span<const Rect> crops);

    // What a picture shows of this frame instead of a part of it
    Warp warp(const Rect& crop) const;

  private:
    using LineRotations = std::array<Rotation, Warp::kRows + 1>;

    Vector rayOf(const Point& point) const;
    // Where the frame has what the smooth camera sees at a point
    Point sourceOf(const Point& point, const Rotation& view) const;
    bool isInside(std::span<const Rect> crops, const Rotation& view) const;

    const Size mFrame;
    const float mFocalLength;
    int64_t mLastFrameNs = 0;
    Rotation mView;  // of the smooth camera
    // Of the camera, for lines evenly spaced over the frame
    LineRotations mLines;
    bool mFollows = false;  // there was a frame before
};

}  // namespace gts6lwifi
