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

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <numbers>

namespace gts6lwifi {

namespace {

constexpr float kNsPerSecond = 1e9f;

// The motion covers the frames that are being processed
constexpr int64_t kHistoryNs = 1'000'000'000;
// Samples that are farther apart miss something
constexpr int64_t kMaxGapNs = 50'000'000;
// The last samples may come after the frame. The camera goes on turning as it
// did for this long.
constexpr int64_t kMaxExtrapolationNs = 20'000'000;

// The smooth camera turns towards the real one by this part of the angle
// between them per second: slowly while the angle is small, so that it stands
// still if the camera only shakes, and faster the nearer it is to the limit,
// to keep up with one that turns on purpose
constexpr float kSlowestRate = 0.5f;
constexpr float kRateAtLimit = 8.0f;
// After a longer time without frames, it begins anew
constexpr float kMaxFrameSeconds = 0.5f;

float dot(const Vector& a, const Vector& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Vector cross(const Vector& a, const Vector& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Vector scale(const Vector& vector, float factor) {
    return {vector[0] * factor, vector[1] * factor, vector[2] * factor};
}

Rotation normalize(const Rotation& rotation) {
    const float factor = 1 / std::sqrt(rotation.w * rotation.w + dot(rotation.v, rotation.v));
    return {rotation.w * factor, scale(rotation.v, factor)};
}

float seconds(int64_t ns) {
    return static_cast<float>(ns) / kNsPerSecond;
}

Point pointIn(const Rect& rect, float x, float y) {
    return {rect.left + rect.width * x, rect.top + rect.height * y};
}

}  // namespace

Rotation Rotation::by(const Vector& vector) {
    const float angle = std::sqrt(dot(vector, vector));
    if (angle == 0) return {};
    return {std::cos(angle / 2), scale(vector, std::sin(angle / 2) / angle)};
}

Rotation Rotation::operator*(const Rotation& other) const {
    const Vector crossed = cross(v, other.v);
    Rotation result;
    result.w = w * other.w - dot(v, other.v);
    for (size_t i = 0; i < v.size(); i++) {
        result.v[i] = w * other.v[i] + other.w * v[i] + crossed[i];
    }
    return result;
}

Vector Rotation::apply(const Vector& vector) const {
    const Vector once = cross(v, vector);
    const Vector twice = cross(v, once);
    Vector result;
    for (size_t i = 0; i < result.size(); i++) {
        result[i] = vector[i] + 2 * (w * once[i] + twice[i]);
    }
    return result;
}

float Rotation::angle() const {
    return 2 * std::atan2(std::sqrt(dot(v, v)), std::abs(w));
}

Vector toImageAxes(const Vector& vector, bool front, int32_t orientation) {
    // Android's axes are x to the right and y up on the screen, and z out of
    // it. The camera on the back looks the other way, and the one on the front
    // has the tablet's right on its left.
    const float x = front ? -vector[0] : vector[0];
    const float y = -vector[1];
    const float z = front ? vector[2] : -vector[2];
    // The image has to be turned clockwise by the orientation to be upright
    const float angle = static_cast<float>(orientation) * std::numbers::pi_v<float> / 180;
    return {x * std::cos(angle) + y * std::sin(angle), y * std::cos(angle) - x * std::sin(angle),
            z};
}

Rotation interpolate(const Rotation& from, const Rotation& to, float fraction) {
    Rotation between = from.inverse() * to;
    if (between.w < 0) between = {-between.w, scale(between.v, -1)};
    const float angle = between.angle();
    // Too small to have an axis
    if (angle < 1e-6f) return from;
    const float factor = fraction * angle / std::sqrt(dot(between.v, between.v));
    return normalize(from * Rotation::by(scale(between.v, factor)));
}

void Motion::add(int64_t timestampNs, const Vector& radiansPerSecond) {
    Rotation rotation;
    if (!mSamples.empty()) {
        const Sample& last = mSamples.back();
        const int64_t ns = timestampNs - last.timestampNs;
        if (ns <= 0) return;
        rotation = last.rotation;
        if (ns > kMaxGapNs) {
            mSamples.clear();
        } else {
            Vector mean;
            for (size_t i = 0; i < mean.size(); i++) {
                mean[i] = (last.rate[i] + radiansPerSecond[i]) / 2;
            }
            rotation = normalize(rotation * Rotation::by(scale(mean, seconds(ns))));
        }
    }
    mSamples.push_back({timestampNs, radiansPerSecond, rotation});
    while (timestampNs - mSamples.front().timestampNs > kHistoryNs) mSamples.pop_front();
}

std::optional<Rotation> Motion::at(int64_t timestampNs) const {
    if (mSamples.empty() || timestampNs < mSamples.front().timestampNs ||
        timestampNs > mSamples.back().timestampNs + kMaxExtrapolationNs) {
        return std::nullopt;
    }
    const auto after = std::upper_bound(
            mSamples.begin(), mSamples.end(), timestampNs,
            [](int64_t time, const Sample& sample) { return time < sample.timestampNs; });
    const Sample& before = *std::prev(after);
    const float elapsed = seconds(timestampNs - before.timestampNs);
    if (after == mSamples.end()) {
        return before.rotation * Rotation::by(scale(before.rate, elapsed));
    }
    return interpolate(before.rotation, after->rotation,
                       elapsed / seconds(after->timestampNs - before.timestampNs));
}

Stabilizer::Stabilizer(Size frame, float focalLength) : mFrame(frame), mFocalLength(focalLength) {}

Rect Stabilizer::shownPart(const Rect& crop) {
    constexpr float kMargin = (1 - kFieldOfView) / 2;
    return {crop.left + crop.width * kMargin, crop.top + crop.height * kMargin,
            crop.width * kFieldOfView, crop.height * kFieldOfView};
}

Vector Stabilizer::rayOf(const Point& point) const {
    return {point.x - static_cast<float>(mFrame.width) / 2,
            point.y - static_cast<float>(mFrame.height) / 2, mFocalLength};
}

Point Stabilizer::sourceOf(const Point& point, const Rotation& view) const {
    const Vector ray = view.apply(rayOf(point));
    const auto height = static_cast<float>(mFrame.height);
    Point source = point;
    // Which line it is on depends on the camera's rotation at that line, which
    // changes little from one to the next
    for (int i = 0; i < 2; i++) {
        const float line = std::clamp(source.y / height, 0.0f, 1.0f) * Warp::kRows;
        const int index = std::min(static_cast<int>(line), Warp::kRows - 1);
        const Rotation camera =
                interpolate(mLines[index], mLines[index + 1], line - static_cast<float>(index));
        const Vector seen = camera.inverse().apply(ray);
        source = {seen[0] / seen[2] * mFocalLength + static_cast<float>(mFrame.width) / 2,
                  seen[1] / seen[2] * mFocalLength + height / 2};
    }
    return source;
}

bool Stabilizer::isInside(std::span<const Rect> crops, const Rotation& view) const {
    constexpr float kColumns[] = {0, 0.5f, 1};
    // More, because the lines have rotations of their own
    constexpr float kRows[] = {0, 0.25f, 0.5f, 0.75f, 1};
    return std::all_of(crops.begin(), crops.end(), [&](const Rect& crop) {
        const Rect shown = shownPart(crop);
        for (const float y : kRows) {
            for (const float x : kColumns) {
                const Point source = sourceOf(pointIn(shown, x, y), view);
                if (source.x < 0 || source.y < 0 || source.x > static_cast<float>(mFrame.width) ||
                    source.y > static_cast<float>(mFrame.height)) {
                    return false;
                }
            }
        }
        return true;
    });
}

void Stabilizer::nextFrame(const Motion& motion, const Exposure& exposure,
                           std::span<const Rect> crops) {
    const float linesPerRow = static_cast<float>(mFrame.height) / Warp::kRows;
    for (size_t i = 0; i < mLines.size(); i++) {
        const auto offsetNs =
                static_cast<int64_t>(static_cast<float>(i) * linesPerRow * exposure.lineNs);
        const std::optional<Rotation> rotation = motion.at(exposure.firstLineNs + offsetNs);
        if (!rotation) {
            // Show the frame as it is
            mLines.fill({});
            mView = {};
            mFollows = false;
            return;
        }
        mLines[i] = *rotation;
    }

    const Rotation& camera = mLines[mLines.size() / 2];
    const float elapsed = seconds(exposure.firstLineNs - mLastFrameNs);
    if (!mFollows || elapsed <= 0 || elapsed > kMaxFrameSeconds) {
        mView = camera;
    } else {
        // The angle that the margins leave around the largest picture
        float limit = 0;
        for (const Rect& crop : crops) {
            limit = std::max(limit, std::min(crop.width, crop.height) * (1 - kFieldOfView) / 2 /
                                            mFocalLength);
        }
        const float distance = limit > 0 ? (mView.inverse() * camera).angle() / limit : 1;
        const float nearLimit = std::min(std::pow(distance, 4.0f), 1.0f);
        const float rate = kSlowestRate + (kRateAtLimit - kSlowestRate) * nearLimit;
        mView = interpolate(mView, camera, 1 - std::exp(-rate * elapsed));
    }
    mLastFrameNs = exposure.firstLineNs;
    mFollows = true;

    // As near to the real camera as it has to be for the frame to have all of
    // the pictures
    if (!isInside(crops, mView)) {
        float outside = 0;
        float inside = 1;
        for (int i = 0; i < 8; i++) {
            const float middle = (outside + inside) / 2;
            (isInside(crops, interpolate(mView, camera, middle)) ? inside : outside) = middle;
        }
        mView = interpolate(mView, camera, inside);
    }
}

Warp Stabilizer::warp(const Rect& crop) const {
    const Rect shown = shownPart(crop);
    Warp result;
    for (int row = 0; row <= Warp::kRows; row++) {
        for (int column = 0; column <= Warp::kColumns; column++) {
            const Point point = pointIn(shown, static_cast<float>(column) / Warp::kColumns,
                                        static_cast<float>(row) / Warp::kRows);
            result.at(column, row) = sourceOf(point, mView);
        }
    }
    return result;
}

}  // namespace gts6lwifi
