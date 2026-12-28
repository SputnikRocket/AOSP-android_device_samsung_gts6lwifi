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

#include "DngColors.h"

#include <cstddef>

namespace gts6lwifi {

namespace {

constexpr std::array<float, 3> kWhiteD50 = {0.9642f, 1.0f, 0.8251f};

// Linear sRGB to CIE XYZ, adapted to D50
constexpr Matrix kSrgbToXyzD50 = {
        0.4360747f, 0.3850649f, 0.1430804f,  //
        0.2225045f, 0.7168786f, 0.0606169f,  //
        0.0139322f, 0.0971045f, 0.7141733f,
};

// Bradford's responses of the eye
constexpr Matrix kBradford = {
        0.8951f,  0.2664f, -0.1614f,  //
        -0.7502f, 1.7135f, 0.0367f,   //
        0.0389f,  -0.0685f, 1.0296f,
};

Matrix multiply(const Matrix& a, const Matrix& b) {
    Matrix result = {};
    for (size_t row = 0; row < 3; row++) {
        for (size_t column = 0; column < 3; column++) {
            for (size_t i = 0; i < 3; i++) {
                result[3 * row + column] += a[3 * row + i] * b[3 * i + column];
            }
        }
    }
    return result;
}

std::array<float, 3> multiply(const Matrix& a, const std::array<float, 3>& b) {
    std::array<float, 3> result = {};
    for (size_t i = 0; i < a.size(); i++) result[i / 3] += a[i] * b[i % 3];
    return result;
}

Matrix diagonal(const std::array<float, 3>& values) {
    return {values[0], 0, 0, 0, values[1], 0, 0, 0, values[2]};
}

Matrix invert(const Matrix& m) {
    const Matrix adjugate = {
            m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
            m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
            m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3],
    };
    const float determinant = m[0] * adjugate[0] + m[1] * adjugate[3] + m[2] * adjugate[6];
    Matrix result = adjugate;
    for (float& value : result) value /= determinant;
    return result;
}

// How colours under a light look under D50
Matrix adaptToD50(const std::array<float, 3>& white) {
    const std::array<float, 3> from = multiply(kBradford, white);
    const std::array<float, 3> to = multiply(kBradford, kWhiteD50);
    const Matrix scale = diagonal({to[0] / from[0], to[1] / from[1], to[2] / from[2]});
    return multiply(invert(kBradford), multiply(scale, kBradford));
}

}  // namespace

DngColors dngColors(const LightTuning& tuning, const std::array<float, 3>& white) {
    DngColors result;
    result.forwardMatrix = multiply(kSrgbToXyzD50, tuning.toSrgb);
    const Matrix withoutGains = diagonal({1 / tuning.gains[0], 1, 1 / tuning.gains[1]});
    result.colorTransform = multiply(
            withoutGains, multiply(invert(result.forwardMatrix), adaptToD50(white)));
    return result;
}

}  // namespace gts6lwifi
