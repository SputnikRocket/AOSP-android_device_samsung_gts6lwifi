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
#include <vector>

namespace aidl::android::hardware::audio::core::gts6lwifi {

// The corners of the screen, as the user sees it: what the four speakers
// play, before the rotation says which one is where (SpeakerRouting.h)
enum Corner : uint8_t { kTopLeft, kTopRight, kBottomLeft, kBottomRight };
constexpr size_t kCornerCount = 4;

// What the processing takes: stereo as it is, and anything with more channels
// as these five, so that it only has two cases
enum BedChannel : uint8_t { kBedLeft, kBedRight, kBedCentre, kBedSurroundLeft, kBedSurroundRight };
constexpr size_t kBedChannelCount = 5;
constexpr size_t kStereoChannelCount = 2;

// -3 dB: one channel for two, as loud as before
constexpr float kHalfPower = 0.70710678f;

// The channels Android plays, of any layout, as a bed; and a bed on the four
// corners of the screen, with nothing else done to it.
class ChannelBed {
  public:
    // Android's channel mask: a bit for each position, in the order of the
    // channels in a frame (AudioChannelLayout's layoutMask)
    ChannelBed(uint32_t channelMask, float sampleRate);

    // Whether it has two channels or more, all at positions it knows
    bool isValid() const { return mValid; }
    size_t inputChannels() const { return mGains.size(); }
    // Of the bed: two or five
    size_t channels() const { return mChannels; }
    bool isStereo() const { return mChannels == kStereoChannelCount; }

    // Each channel's volume, in the order of the frame, 1 at first: it glides
    // there from the next frames on, or is there after a reset()
    void setVolumes(const std::vector<float>& volumes);
    static constexpr float kVolumeFrames = 480;  // 10 ms at 48 kHz

    // From interleaved frames of inputChannels() to ones of channels()
    void gather(const int16_t* frames, float* bed, size_t frameCount);
    void gather(const float* frames, float* bed, size_t frameCount);

    // From a bed's frames to frames of kCornerCount
    void toCorners(const float* bed, float* corners, size_t frameCount);
    // Nothing of the sound so far in the next
    void reset();

  private:
    template <typename Sample>
    void gatherFrom(const Sample* frames, float* bed, size_t frameCount);

    size_t mChannels;
    bool mValid;
    // For each channel in, how much of it goes to each one of the bed's
    std::vector<std::array<float, kBedChannelCount>> mGains;
    std::vector<float> mVolumes, mTargetVolumes;
    // The lows of the four channels on the sides (first-order low-pass)
    float mLowPass;
    std::array<float, kCornerCount> mLows = {};
};

// 16-bit samples of full scale 1, rounded and held to what fits
void toInt16(const float* samples, int16_t* out, size_t count);
void toFloat(const int16_t* samples, float* out, size_t count);

// The same for 24-bit samples, each packed in three bytes, and 32-bit ones,
// of which a float keeps the upper 24 bits
void toInt24(const float* samples, uint8_t* out, size_t count);
void toFloat24(const uint8_t* samples, float* out, size_t count);
void toInt32(const float* samples, int32_t* out, size_t count);
void toFloat(const int32_t* samples, float* out, size_t count);

// 24-bit samples as the sound card takes them, each in the lower three bytes
// of a 32-bit word
void toInt24(const float* samples, int32_t* out, size_t count);
void toFloat24(const int32_t* samples, float* out, size_t count);

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
