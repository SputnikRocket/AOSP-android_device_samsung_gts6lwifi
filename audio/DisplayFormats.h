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

#include <cstddef>
#include <cstdint>
#include <vector>

namespace aidl::android::hardware::audio::core::gts6lwifi {

// Uncompressed sound that a display plays: at each of the rates, with this
// many channels (2, 6 for 5.1, or 8 for 7.1) and bits
struct DisplayFormat {
    int channels;
    int bits;  // 16 or 24
    std::vector<int> rates;

    bool operator==(const DisplayFormat&) const = default;
};

// What a display says of its sound in its EDID, which the kernel hands on as
// EDID-like data (ELD), read from the sound card's "ELD" control. 16-bit stereo
// at 48 kHz, which every display with sound plays, is always there, and first.
std::vector<DisplayFormat> parseDisplayFormats(const std::vector<uint8_t>& eld);

// Android's order of the channels, to the one that the ADSP has on
// DisplayPort: the output's channel i is the input's order[i]
const size_t* displayChannelOrder(int channels);

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
