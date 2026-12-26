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
#include <complex>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "SpeakerRouting.h"
#include "SpeakerTuning.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

// A second-order IIR filter (transposed direct form II)
class Biquad {
  public:
    // Zölzer's peaking filter: the gain at the centre frequency, its Q the
    // centre over the bandwidth
    static Biquad peaking(float sampleRate, const EqFilter& filter);
    // A high-pass filter (Bristow-Johnson's), of quality factor q
    static Biquad highPass(float sampleRate, float cornerHz, double q);

    void process(float* samples, size_t count);
    // An even number of filters, each on its own samples, in lockstep: the
    // same results as each filter's process(), two filters to a vector
    template <size_t N>
    static void processLanes(const std::array<Biquad*, N>& filters,
                             const std::array<float*, N>& samples, size_t count);
    void reset() { mZ1 = mZ2 = 0; }
    // The gain of its response at a frequency, as a factor
    double response(float sampleRate, float frequencyHz) const;

  private:
    double mB0 = 1, mB1 = 0, mB2 = 0, mA1 = 0, mA2 = 0;
    double mZ1 = 0, mZ2 = 0;
};

// A Butterworth high-pass filter of order 4
std::array<Biquad, 2> butterworthHighPass(float sampleRate, float cornerHz);

// A static gain curve: the output level (dB) for each input level (dB),
// linear between the points, and beyond them along the end segments
struct GainCurve {
    std::array<float, 5> in = {-96, 0};
    std::array<float, 5> out = {-96, 0};
    size_t count = 2;

    float outputDb(float levelDb) const;
    float gainDb(float levelDb) const { return outputDb(levelDb) - levelDb; }
};

// A band's curve: gainDb at low levels, fullScaleDb out at full scale, with
// the compression between rising with the level
GainCurve bandCurve(int gainDb, int fullScaleDb);

// A full-band compressor or limiter. It works in blocks: it measures each
// block's level, and moves its gain towards the curve's for it, with the
// attack time when the gain falls and the release time when it rises (10 to
// 90 %), from the start of the block to its end. With lookahead, it plays
// each block a block late, with the gain of the next block's level if that
// is lower: a limiter, with no attack time, then holds peaks to its curve.
class Dynamics {
  public:
    enum class Detector {
        kPeak,
        kRms,
        kPeakHold,  // the peak over the last second, smoothed
    };

    Dynamics(Detector detector, float sampleRate, size_t blockSize, bool lookahead);

    void set(const GainCurve& curve, float attackMs, float releaseMs);
    void process(float* block);
    void reset();

  private:
    float level(const float* block);

    const Detector mDetector;
    const float mSampleRate;
    const size_t mBlockSize;
    const bool mLookahead;
    GainCurve mCurve;
    float mAttack = 0;
    float mRelease = 0;

    float mGain = 1;
    float mNextTarget = 1;
    std::vector<float> mDelayed;
    std::vector<float> mPeaks;
    size_t mPeakIndex = 0;
    float mHeldLevel = 0;
    float mHeldPeak = 0;  // the largest of mPeaks
};

// An in-place complex FFT of a power of two (4 or more), on separate real and
// imaginary parts
class Fft {
  public:
    explicit Fft(size_t size);

    size_t size() const { return mSize; }
    void forward(float* re, float* im) const;
    // Scaled: the inverse of forward()
    void inverse(float* re, float* im) const;

  private:
    void transform(float* re, float* im, const float* twiddleIm, float sign) const;

    const size_t mSize;
    std::vector<std::pair<uint32_t, uint32_t>> mSwaps;  // the bit reversal
    // The twiddles of each stage from the third on, one stage after the other
    std::vector<float> mTwiddleRe;
    std::vector<float> mTwiddleIm;
    std::vector<float> mTwiddleImInverse;
};

// The FFT of a real signal of a power of two (8 or more), from a complex FFT
// of half its size: the bins from 0 to size / 2
class RealFft {
  public:
    explicit RealFft(size_t size);

    size_t bins() const { return mHalf.size() + 1; }
    // From size samples to bins() bins
    void forward(const float* samples, float* re, float* im) const;
    // The inverse of forward(); the bins are overwritten
    void inverse(float* re, float* im, float* samples) const;

  private:
    const Fft mHalf;
    // e^(-2 pi i k / size), for k up to size / 4
    std::vector<float> mWRe;
    std::vector<float> mWIm;
};

// The bands' dynamics, on short-time spectra: blocks of a hop, in frames of
// two hops (sqrt-Hann windows). Two banks of bands, one after the other, as
// stock's engine has them: the three lowest bands, then the nine above.
// Each band has its gain curve and times; a band's gain applies to the
// frequencies in it, the bands overlapping at the crossovers, where their
// gains blend. It plays each block a block (a hop) late.
class MultibandCompressor {
  public:
    static constexpr size_t kHop = 256;
    static constexpr size_t kFftSize = 2 * kHop;
    static constexpr size_t kBins = kFftSize / 2 + 1;

    explicit MultibandCompressor(float sampleRate);

    void set(const VolumeStepTuning& step);
    void process(float* block);
    void reset();

    // The bands' gains (dB), for tests: the low bank's, then the high bank's
    std::vector<float> gainsDb() const;

  private:
    static constexpr int kPass = -1;  // a band with no dynamics

    struct Band {
        int parameter;  // the tuning's band, or kPass
        GainCurve curve;
        bool enabled = false;
        float attack = 0;
        float release = 0;
        float gain = 1;
        // The bins it covers, from first on: its weights there, and the
        // weights of its level's measurement
        size_t first = 0;
        std::vector<float> weights;
        std::vector<float> measure;
    };

    using Bank = std::vector<Band>;

    Bank makeBank(const std::vector<float>& crossoversHz, const std::vector<int>& parameters) const;
    void apply(Bank& bank);

    const float mSampleRate;
    const RealFft mFft;
    std::array<float, kFftSize> mWindow;
    Bank mLow;
    Bank mHigh;

    std::array<float, kFftSize> mInput = {};
    std::array<float, kFftSize> mOverlap = {};
    std::array<float, kFftSize> mFrame = {};
    std::array<float, kBins> mRe = {};
    std::array<float, kBins> mIm = {};
    std::array<float, kBins> mBinGain = {};
};

// One speaker's processing: its equalizer, then the dynamics of the volume
// step.
class SpeakerChannel {
  public:
    static constexpr size_t kBlockFrames = MultibandCompressor::kHop;
    // The bands' delay and the limiter's lookahead
    static constexpr size_t kLatencyFrames = 2 * kBlockFrames;

    SpeakerChannel(float sampleRate, const SpeakerEq& eq);

    void set(const VolumeStepTuning& step);
    void process(float* block);
    // The four speakers' channels, each on its own block: the same as each
    // one's process(), with their filters run in lockstep
    static void processLanes(const std::array<SpeakerChannel*, kSpeakerCount>& channels,
                             const std::array<float*, kSpeakerCount>& blocks);
    void reset();

  private:
    // Between the input filters and the output filter: the quiet boost and
    // the bands
    void processMiddle(float* block);
    // After the output filter: the compressor, the limiter and the gain
    void processEnd(float* block);

    std::array<Biquad, kEqFilters> mEq;
    std::array<Biquad, 2> mHighPassIn;
    std::array<Biquad, 2> mHighPassOut;
    Dynamics mQuietBoost;
    MultibandCompressor mBands;
    bool mCompressorEnabled = false;
    Dynamics mCompressor;
    Dynamics mLimiter;
    float mOutputGain = 1;
    float mTargetOutputGain = 1;
};

// The four speakers' processing, on the sound card's interleaved frames, by
// the volume step
class SpeakerTuner {
  public:
    static constexpr size_t kBlockFrames = SpeakerChannel::kBlockFrames;
    // A block to gather, and the channels' delay
    static constexpr size_t kLatencyFrames = kBlockFrames + SpeakerChannel::kLatencyFrames;

    explicit SpeakerTuner(float sampleRate);

    // In place, at a full scale of 1: the frames out are kLatencyFrames behind
    // the frames in
    void process(float* frames, size_t frameCount, int volumeStep);
    void reset();

  private:
    void setStep();
    void processBlock();

    std::vector<SpeakerChannel> mChannels;
    int mStep = -1;
    int mNextStep = kVolumeSteps - 1;
    std::array<std::array<float, kBlockFrames>, kSpeakerCount> mIn = {};
    std::array<std::array<float, kBlockFrames>, kSpeakerCount> mOut = {};
    size_t mFill = 0;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
