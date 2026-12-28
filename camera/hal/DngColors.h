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

namespace gts6lwifi {

using Matrix = std::array<float, 9>;  // 3x3, row by row

// What a camera's tuning has for a light: the gains for red and blue that make
// its white neutral, and the matrix from the sensor's RGB, after them, to
// linear sRGB
struct LightTuning {
    std::array<float, 2> gains;
    Matrix toSrgb;
};

// The matrices for a light that DNG files, and Android's camera
// characteristics, describe the colours of raw frames with
struct DngColors {
    // From CIE XYZ to the sensor's RGB, without the gains
    Matrix colorTransform;
    // From the sensor's RGB, after the gains, to CIE XYZ with a D50 white point
    Matrix forwardMatrix;
};

// `white` is the light's white point in CIE XYZ, with Y = 1
DngColors dngColors(const LightTuning& tuning, const std::array<float, 3>& white);

}  // namespace gts6lwifi
