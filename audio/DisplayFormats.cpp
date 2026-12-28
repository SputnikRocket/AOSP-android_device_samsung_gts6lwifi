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

#include "DisplayFormats.h"

#include <array>

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// The ELD's layout: High Definition Audio Specification, 7.3.3.34.1. The short
// audio descriptors (SADs) in it are as in the EDID: CTA-861, 7.5.2.
constexpr size_t kNameLengthByte = 4;  // its lower 5 bits
constexpr size_t kSadCountByte = 5;    // its upper 4 bits
constexpr size_t kSpeakersByte = 7;
constexpr size_t kNameByte = 20;  // the SADs follow the name
constexpr size_t kSadSize = 3;

constexpr uint8_t kLpcm = 1;  // a SAD's format
constexpr uint8_t kSad16Bit = 1 << 0;
constexpr uint8_t kSad24Bit = 1 << 2;

// A SAD's bits for the rates, from the lowest
constexpr std::array<int, 7> kRates = {32000, 44100, 48000, 88200, 96000, 176400, 192000};
constexpr uint8_t kRate48000 = 1 << 2;

struct Layout {
    int channels;
    uint8_t speakers;  // that it needs, by the speaker allocation's bits
};
constexpr uint8_t kFrontPair = 1 << 0;
constexpr uint8_t kSubwoofer = 1 << 1;
constexpr uint8_t kCenter = 1 << 2;
constexpr uint8_t kRearPair = 1 << 3;
constexpr uint8_t kRearCenterPair = 1 << 6;
constexpr uint8_t k5Point1 = kFrontPair | kSubwoofer | kCenter | kRearPair;
constexpr std::array<Layout, 3> kLayouts = {
        {{2, 0}, {6, k5Point1}, {8, k5Point1 | kRearCenterPair}}};

}  // namespace

std::vector<DisplayFormat> parseDisplayFormats(const std::vector<uint8_t>& eld) {
    std::vector<DisplayFormat> formats;
    // Without a readable ELD, there are no SADs
    const bool hasSads = eld.size() > kNameByte;
    const size_t sadCount = hasSads ? eld[kSadCountByte] >> 4 : 0;
    const uint8_t speakers = hasSads ? eld[kSpeakersByte] : 0;
    const size_t firstSad = hasSads ? kNameByte + (eld[kNameLengthByte] & 0x1f) : 0;

    for (const Layout& layout : kLayouts) {
        if ((speakers & layout.speakers) != layout.speakers) continue;
        for (const int bits : {16, 24}) {
            uint8_t rates = layout.channels == 2 && bits == 16 ? kRate48000 : 0;
            for (size_t i = 0; i < sadCount; i++) {
                const size_t sad = firstSad + i * kSadSize;
                if (sad + kSadSize > eld.size()) break;
                const bool fits = ((eld[sad] >> 3) & 0xf) == kLpcm &&
                                  (eld[sad] & 0x7) + 1 >= layout.channels &&
                                  (eld[sad + 2] & (bits == 16 ? kSad16Bit : kSad24Bit)) != 0;
                if (fits) rates |= eld[sad + 1];
            }
            DisplayFormat format{layout.channels, bits, {}};
            for (size_t i = 0; i < kRates.size(); i++) {
                if ((rates & (1 << i)) != 0) format.rates.push_back(kRates[i]);
            }
            if (!format.rates.empty()) formats.push_back(std::move(format));
        }
    }
    return formats;
}

// Android: front left and right, center, subwoofer, back left and right, side
// left and right. The ADSP: the subwoofer before the center, and in 7.1, the
// sides before the back. 5.1 has one pair at the back or the sides.
const size_t* displayChannelOrder(int channels) {
    static constexpr std::array<size_t, 6> k5Point1Order = {0, 1, 3, 2, 4, 5};
    static constexpr std::array<size_t, 8> k7Point1Order = {0, 1, 3, 2, 6, 7, 4, 5};
    if (channels == 6) return k5Point1Order.data();
    return k7Point1Order.data();  // stereo's, too
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
