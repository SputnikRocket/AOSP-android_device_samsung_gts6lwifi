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

#include "SpeakerDsp.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

// The two microphones, in the order the sound card records them
constexpr size_t kMicCount = 2;
constexpr size_t kSubMic = 0;
constexpr size_t kMainMic = 1;

// Lowers the wind's rumble and the microphones' own hiss, on short-time
// spectra: blocks of a hop, in frames of two hops (sqrt-Hann windows). Both
// microphones get the same gains, so that sounds stay in their places. It
// plays each block a block (a hop) late.
class MicNoiseReduction {
  public:
    // fftSize: a power of two, of two hops
    MicNoiseReduction(float sampleRate, size_t fftSize);

    // Each microphone's block of a hop, in place. The hiss is that of the
    // microphones in use: of the main one, or of the louder one in each bin
    void process(const std::array<float*, kMicCount>& blocks, bool stereo);

    // How much of the wind's reduction is applied, 0 to 1, for tests
    float wind() const { return mWind; }

  private:
    void updateWind();
    void updateGains(bool stereo);

    struct Mic {
        std::vector<float> input;    // the last two hops
        std::vector<float> overlap;  // of the frame before, a hop
        std::vector<float> re;
        std::vector<float> im;
    };

    const size_t mHop;
    const RealFft mFft;
    std::vector<float> mWindow;
    std::vector<float> mFrame;
    std::array<Mic, kMicCount> mMics;

    // The power of white noise at full scale in a bin
    const float mBinReference;

    // The hiss's gain in each bin (dB), and the level at and above which it is 0
    std::vector<float> mHissThresholdDb;
    std::vector<float> mHissGainDb;
    const float mHissRelease;

    // The microphones' spectra, over the bins where wind shows, smoothed
    const size_t mWindBegin;
    const size_t mWindEnd;
    const float mWindSmoothing;
    std::vector<float> mPowerSub, mPowerMain, mCrossRe, mCrossIm;
    std::vector<float> mWindGainDb;  // each bin's gain in full wind
    float mWind = 0;
};

// Evens out the level: quiet sound up, by the gain curve, and loud sound
// down, at once, and up again only after a while. A peak limiter follows. It
// plays each block a block late, as it lowers its gain ahead of the peaks.
class MicLeveler {
  public:
    // The highest sample it plays
    static constexpr float kCeiling = 0.891f;  // -1 dB

    MicLeveler(float sampleRate, size_t blockSize);

    // Each channel's block, in place, with the same gain
    void process(const std::array<float*, kMicCount>& blocks, size_t channels);

  private:
    const size_t mBlockSize;
    const float mSmoothing;
    const float mRelease;
    const float mLimiterRelease;
    const size_t mHoldBlocks;

    float mPower = 0;
    float mGainDb = 0;
    bool mStarted = false;
    size_t mHold = 0;  // the blocks left until the gain may rise
    float mLimiterGain = 1;
    float mGain = 0;  // at the end of the block played last
    float mDelayedPeak = 0;
    std::array<std::vector<float>, kMicCount> mDelayed;
};

// The microphones' processing for recordings: each one's equalizer, a
// high-pass filter, the noise reduction, then the level. From the sound
// card's frames, of both microphones, to the stream's: the main one for
// mono, both for stereo.
class MicTuner {
  public:
    // channels: 1 or 2
    MicTuner(int sampleRate, size_t channels);

    // The frames out are latencyFrames() behind the frames in
    void process(const int16_t* in, int16_t* out, size_t frameCount);
    size_t latencyFrames() const;

  private:
    static constexpr size_t kLevelerBlocks = 4;  // in a block

    void processBlock();

    const size_t mChannels;
    const size_t mBlockSize;
    std::array<std::vector<Biquad>, kMicCount> mFilters;
    std::array<float, kMicCount> mGains;
    MicNoiseReduction mNoiseReduction;
    MicLeveler mLeveler;
    std::array<std::vector<float>, kMicCount> mBlocks;
    std::vector<int16_t> mOut;
    size_t mFill = 0;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
