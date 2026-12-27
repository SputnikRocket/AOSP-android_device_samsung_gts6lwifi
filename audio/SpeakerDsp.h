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
    // All-pass sections of first and second order, for a Crossover: the poles
    // of their analog prototype are at the cutoff, the second order's pair
    // with the damping given
    static Biquad allPass(float sampleRate, float cutoffHz);
    static Biquad allPass(float sampleRate, float cutoffHz, double damping);

    void process(float* samples, size_t count);
    // One filter, or an even number of them, each on its own samples, in
    // lockstep: the same results as each filter's process(), two filters to a
    // vector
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
// linear between the points. Above the last one, the output stays at its level.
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
// 90 %). A gain that rises is applied a block later, and the gain applied moves
// in a line through each block. With lookahead, it plays each block a block
// late: a limiter, with no attack time, then holds peaks to its curve.
class Dynamics {
  public:
    enum class Detector {
        kPeak,
        kRms,
        // The peak over the last second, smoothed. The gain is kept from
        // lifting it over full scale.
        kPeakHold,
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
    float mLast = 1;     // the last block's gain
    float mApplied = 1;  // the gain at the last block's end
    std::vector<float> mDelayed;
    float mPeak = 0;  // the block's, for the peak detectors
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

// Splits a signal in two at a cutoff, steeply, with an elliptic filter pair:
// the half sum and the half difference of two all-pass branches. The two parts
// together have all of the signal's power, and add up to it through one of the
// branches, an all-pass filter.
class Crossover {
  public:
    // The dampings of the filter's pole pairs (its real pole is on its own),
    // from the least damped: two or three pairs, a filter of order 5 or 7
    Crossover(float sampleRate, float cutoffHz, const std::vector<double>& dampings);

    // The part below the cutoff stays in low, which has the signal at the
    // start; the part above goes to high
    template <size_t N>
    static void split(const std::array<Crossover*, N>& crossovers, const std::array<float*, N>& low,
                      const std::array<float*, N>& high, size_t count);
    // The all-pass filter that the sum of a split's parts has, for signals
    // that join them without going through the split
    template <size_t N>
    static void align(const std::array<Crossover*, N>& crossovers,
                      const std::array<float*, N>& samples, size_t count);
    void reset();

  private:
    std::vector<Biquad> mOdd;   // the branch with the real pole
    std::vector<Biquad> mEven;  // the other one
    std::vector<Biquad> mAlign;
};

// The dynamics of one band: its gain curve and how fast its gain follows
struct BandDynamics {
    bool enabled = false;
    GainCurve curve;
    float fullScaleDb = 0;
    float attack = 0;
    float release = 0;
    float gain = 1;

    void set(const VolumeStepTuning& step, size_t band, size_t blockSize, float sampleRate);
    // Moves the gain for a block of the RMS level given (dB). The output's
    // level is kept to the band's at full scale, less by shareDb (0 or below)
    // where the band has only a share of the power around it.
    void follow(float levelDb, float shareDb);
};

// The dynamics of the three lowest bands, in the time domain: the signal is
// split at the crossovers, and each block of each part is measured (RMS) and
// scaled, its gain moving in a line through the block, before the parts are put
// back together. The gain follows a block's level, not the waveform, which is
// what keeps loud bass clean.
class LowBands {
  public:
    static constexpr size_t kBlock = 256;
    static constexpr size_t kBands = 3;

    explicit LowBands(float sampleRate);

    void set(const VolumeStepTuning& step);
    template <size_t N>
    static void process(const std::array<LowBands*, N>& banks, const std::array<float*, N>& blocks);
    void reset();

    // The bands' gains (dB), for tests
    std::vector<float> gainsDb() const;

  private:
    // The three bands, and the rest above them, which passes as it is
    static constexpr size_t kParts = kBands + 1;

    void applyGains();

    const float mSampleRate;
    std::vector<Crossover> mCrossovers;
    std::array<BandDynamics, kBands> mBands;
    std::array<float, kBands> mLast;     // the last block's gains
    std::array<float, kBands> mApplied;  // the gains at the last block's end
    std::array<std::array<float, kBlock>, kParts> mParts = {};
};

// The dynamics of the nine bands above. Each block, a hop, is measured with the
// one before it, as a short-time spectrum (a Hann window): the bands' levels
// give their gains. The gains make a linear-phase filter, short enough to run
// exactly with fast convolution, and each block fades from the last filter to
// the new one, a block (a hop) late: so the gains change without distortion.
class HighBands {
  public:
    static constexpr size_t kHop = 256;
    static constexpr size_t kFftSize = 2 * kHop;
    static constexpr size_t kBins = kFftSize / 2 + 1;

    explicit HighBands(float sampleRate);

    void set(const VolumeStepTuning& step);
    void process(float* block);
    void reset();

    // The bands' gains (dB), for tests
    std::vector<float> gainsDb() const;

  private:
    // Each side of the filter's middle
    static constexpr size_t kHalfTaps = kHop / 2;
    static constexpr size_t kHistory = kFftSize + kHalfTaps;

    using Bins = std::array<float, kBins>;

    struct Band {
        BandDynamics dynamics;
        // The bins it covers, from first on, and its weights there, for its
        // level
        size_t first = 0;
        std::vector<float> weights;
        // Its part of the filter's response, all of the bins
        Bins response;
        float power = 0;
    };

    // The filter's response, for the frame in mFrame
    void measure();
    void filter(const Bins& response, float* out);

    const float mSampleRate;
    const RealFft mFft;
    std::array<float, kFftSize> mWindow;
    std::vector<float> mFade;
    // The first one is what is below the bands, which passes as it is
    std::vector<Band> mBands;

    std::array<float, kHistory> mInput = {};
    std::array<float, kFftSize> mFrame = {};
    Bins mResponse;
    Bins mRe = {};
    Bins mIm = {};
};

// One speaker's processing: its equalizer, then the dynamics of the volume
// step.
class SpeakerChannel {
  public:
    static constexpr size_t kBlockFrames = HighBands::kHop;
    // The bands' delay and the limiter's lookahead
    static constexpr size_t kLatencyFrames = 2 * kBlockFrames;

    SpeakerChannel(float sampleRate, const SpeakerEq& eq);

    void set(const VolumeStepTuning& step);
    void process(float* block);
    // The four speakers' channels, each on its own block: the same as each
    // one's process(), with their filters run in lockstep
    template <size_t N>
    static void processLanes(const std::array<SpeakerChannel*, N>& channels,
                             const std::array<float*, N>& blocks);
    void reset();

  private:
    // After the output filter: the compressor, the limiter and the gain
    void processEnd(float* block);

    std::array<Biquad, kEqFilters> mEq;
    std::array<Biquad, 2> mHighPassIn;
    std::array<Biquad, 2> mHighPassOut;
    Dynamics mQuietBoost;
    LowBands mLowBands;
    HighBands mHighBands;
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
