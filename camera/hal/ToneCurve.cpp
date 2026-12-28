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

#include "ToneCurve.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <span>

namespace gts6lwifi {

namespace {

// libcamera's gamma, which its values have
constexpr float kFrameGamma = 2.2f;

float srgb(float linear) {
    return linear <= 0.0031308f ? 12.92f * linear
                                : 1.055f * std::pow(linear, 1 / 2.4f) - 0.055f;
}

float rec709(float linear) {
    return linear < 0.018f ? 4.5f * linear : 1.099f * std::pow(linear, 0.45f) - 0.099f;
}

// Interpolates between a curve's (in, out) points, which are in ascending order
float interpolate(std::span<const float> points, float in) {
    size_t next = 0;
    while (next < points.size() && points[next] < in) next += 2;
    if (next == 0) return points[1];
    if (next >= points.size()) return points.back();
    const float width = points[next] - points[next - 2];
    return std::lerp(points[next - 1], points[next + 1], (in - points[next - 2]) / width);
}

// Has the output for a channel and a linear input
ToneCurve sample(const std::function<float(size_t, float)>& function) {
    ToneCurve curve;
    for (size_t i = 0; i < curve.size(); i++) {
        const float value = static_cast<float>(i) / static_cast<float>(curve.size() - 1);
        const float linear = std::pow(value, kFrameGamma);
        for (size_t channel = 0; channel < curve[i].size(); channel++) {
            curve[i][channel] = std::clamp(function(channel, linear), 0.0f, 1.0f);
        }
    }
    return curve;
}

}  // namespace

std::optional<ToneCurve> toneCurveOf(const CameraMetadata& settings) {
    const camera_metadata_ro_entry mode = settings.find(ANDROID_TONEMAP_MODE);
    if (mode.count == 0) return std::nullopt;
    switch (mode.data.u8[0]) {
        case ANDROID_TONEMAP_MODE_CONTRAST_CURVE: {
            constexpr std::array<uint32_t, 3> kTags = {
                    ANDROID_TONEMAP_CURVE_RED, ANDROID_TONEMAP_CURVE_GREEN,
                    ANDROID_TONEMAP_CURVE_BLUE};
            std::array<std::span<const float>, 3> points;
            for (size_t channel = 0; channel < points.size(); channel++) {
                const camera_metadata_ro_entry entry = settings.find(kTags[channel]);
                if (entry.count < 4 || entry.count % 2 != 0) return std::nullopt;
                points[channel] = {entry.data.f, entry.count};
            }
            return sample([&points](size_t channel, float linear) {
                return interpolate(points[channel], linear);
            });
        }
        case ANDROID_TONEMAP_MODE_GAMMA_VALUE: {
            const camera_metadata_ro_entry gamma = settings.find(ANDROID_TONEMAP_GAMMA);
            if (gamma.count == 0 || !(gamma.data.f[0] > 0)) return std::nullopt;
            return sample([exponent = 1 / gamma.data.f[0]](size_t, float linear) {
                return std::pow(linear, exponent);
            });
        }
        case ANDROID_TONEMAP_MODE_PRESET_CURVE: {
            const camera_metadata_ro_entry preset = settings.find(ANDROID_TONEMAP_PRESET_CURVE);
            const bool isRec709 = preset.count > 0 &&
                                  preset.data.u8[0] == ANDROID_TONEMAP_PRESET_CURVE_REC709;
            return sample([isRec709](size_t, float linear) {
                return isRec709 ? rec709(linear) : srgb(linear);
            });
        }
        default:
            return std::nullopt;
    }
}

}  // namespace gts6lwifi
