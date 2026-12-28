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

/*
 * What stock's recording library does to the two microphones, written here
 * from measurements of it: the library, run on a PC, was given tones, noise
 * and steps, and the tables below are its responses. Its order is kept: the
 * equalizer, the high-pass filter, the reduction of wind and hiss, then the
 * level. Nothing of the library is needed on the tablet.
 */

#include "MicTuning.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// A point of a curve
struct Point {
    float x;
    float y;
};

// Linear between the points, and level beyond them
template <size_t N>
float interpolate(const std::array<Point, N>& points, float x) {
    if (x <= points.front().x) {
        return points.front().y;
    }
    for (size_t i = 1; i < N; i++) {
        if (x < points[i].x) {
            const Point& a = points[i - 1];
            const Point& b = points[i];
            return a.y + (b.y - a.y) * (x - a.x) / (b.x - a.x);
        }
    }
    return points.back().y;
}

// Each microphone's equalizer: peaking filters and a gain, within about 1 dB
// of stock's response from 50 Hz to 16 kHz. Most of it is the deep cut at 11
// kHz, where a microphone behind a hole in the case resonates.
struct MicEq {
    float gainDb;
    std::array<EqFilter, 4> filters;
};

constexpr std::array<MicEq, kMicCount> kMicEqs = {{
        // Sub
        {-1.8, {{{307, 549, 5.5}, {1765, 579, 3.0}, {9463, 4853, -7.6}, {11342, 2130, -12.6}}}},
        // Main
        {-2.4, {{{247, 606, 6.9}, {2195, 1477, 4.2}, {7601, 5447, -1.2}, {11148, 2498, -16.4}}}},
}};

// A filter needs its centre below this part of the sample rate
constexpr float kHighestCentre = 0.45;

constexpr float kMicHighPassHz = 55;

// The level (dB below full scale) under which white noise is taken for the
// microphones' hiss, by the logarithm of the frequency (Hz): as much below
// it as the noise is, it is turned down, to kHissFloorDb at most
constexpr std::array<Point, 7> kHissThresholdsDb = {{
        {2.4, -58},   // 250 Hz
        {2.66, -63},  // 460 Hz
        {2.95, -68},  // 900 Hz
        {3.3, -73},   // 2 kHz
        {3.6, -77},   // 4 kHz
        {3.9, -80},   // 8 kHz
        {4.2, -84},   // 16 kHz
}};
constexpr float kHissFloorDb = -12;
constexpr float kHissReleaseMs = 50;

// Wind blows on each microphone on its own, while sound of low frequencies
// reaches both alike: their coherence there tells the two apart
constexpr float kWindLowHz = 80;
constexpr float kWindHighHz = 300;
constexpr float kWindSmoothingMs = 150;
// How much of the reduction applies, by the coherence, and by the level (dB
// below full scale) in those frequencies
constexpr std::array<Point, 2> kWindByCoherence = {{{0.45, 1}, {0.75, 0}}};
constexpr std::array<Point, 2> kWindByLevel = {{{-52, 0}, {-42, 1}}};
// The reduction (dB) by the frequency (Hz)
constexpr std::array<Point, 5> kWindGainsDb = {{
        {75, -14.4},
        {110, -13.2},
        {230, -8.3},
        {460, -5},
        {700, -4.7},
}};

// The leveler's gain (dB) for the level of a sine (its peak, dB below full
// scale). The quietest sounds get a little less, as they are mostly noise.
constexpr std::array<Point, 9> kLevelGainsDb = {{
        {-80, 24.5},
        {-70, 27.3},
        {-60, 29.8},
        {-50, 29.9},
        {-40, 26.8},
        {-30, 20.4},
        {-20, 12.8},
        {-15, 10},
        {0, -5},
}};
constexpr float kLevelSmoothingMs = 20;
constexpr float kLevelHoldMs = 1100;
constexpr float kLevelReleaseMs = 400;
constexpr float kLimiterReleaseMs = 100;

float dbToGain(float db) {
    return std::pow(10.0f, db / 20);
}

float powerToDb(float power) {
    return 10 * std::log10(std::max(power, 1e-20f));
}

// The part of the way to its target that a one-pole smoother moves in a block
float step(float timeMs, size_t blockSize, float sampleRate) {
    return 1 - std::exp(-1000 * static_cast<float>(blockSize) / (sampleRate * timeMs));
}

// About 10 ms, as the bins are to be as wide at each sample rate
size_t fftSizeFor(int sampleRate) {
    size_t size = 512;
    while (size > 64 && static_cast<size_t>(sampleRate) * 512 <= 48000 * size / 2) {
        size /= 2;
    }
    return size;
}

}  // namespace

MicNoiseReduction::MicNoiseReduction(float sampleRate, size_t fftSize)
    : mHop(fftSize / 2),
      mFft(fftSize),
      mFrame(fftSize),
      // The windows' squares sum to half their size
      mBinReference(static_cast<float>(fftSize) / 2),
      mHissRelease(step(kHissReleaseMs, mHop, sampleRate)),
      mWindBegin(static_cast<size_t>(
              std::ceil(kWindLowHz * static_cast<float>(fftSize) / sampleRate))),
      mWindEnd(static_cast<size_t>(kWindHighHz * static_cast<float>(fftSize) / sampleRate) + 1),
      mWindSmoothing(step(kWindSmoothingMs, mHop, sampleRate)) {
    for (size_t n = 0; n < fftSize; n++) {
        mWindow.push_back(std::sin(std::numbers::pi_v<float> * (static_cast<float>(n) + 0.5f) /
                                   static_cast<float>(fftSize)));
    }
    for (Mic& mic : mMics) {
        mic.input.resize(fftSize);
        mic.overlap.resize(mHop);
        mic.re.resize(mFft.bins());
        mic.im.resize(mFft.bins());
    }
    for (size_t k = 0; k < mFft.bins(); k++) {
        const float hz = static_cast<float>(k) * sampleRate / static_cast<float>(fftSize);
        // White noise of a level has the less in each bin, the higher the
        // sample rate: the thresholds are for 48 kHz
        mHissThresholdDb.push_back(interpolate(kHissThresholdsDb, std::log10(std::max(hz, 1.0f))) +
                                   10 * std::log10(sampleRate / 48000));
        mWindGainDb.push_back(interpolate(kWindGainsDb, hz));
    }
    mHissGainDb.resize(mFft.bins());
    for (auto* smoothed : {&mPowerSub, &mPowerMain, &mCrossRe, &mCrossIm}) {
        smoothed->resize(mWindEnd - mWindBegin);
    }
}

void MicNoiseReduction::updateWind() {
    const Mic& sub = mMics[kSubMic];
    const Mic& main = mMics[kMainMic];
    float cross = 0, both = 0, powerSub = 0, powerMain = 0;
    for (size_t k = mWindBegin; k < mWindEnd; k++) {
        const size_t i = k - mWindBegin;
        const auto smooth = [this](float& value, float next) {
            value += mWindSmoothing * (next - value);
        };
        smooth(mPowerSub[i], sub.re[k] * sub.re[k] + sub.im[k] * sub.im[k]);
        smooth(mPowerMain[i], main.re[k] * main.re[k] + main.im[k] * main.im[k]);
        smooth(mCrossRe[i], sub.re[k] * main.re[k] + sub.im[k] * main.im[k]);
        smooth(mCrossIm[i], sub.im[k] * main.re[k] - sub.re[k] * main.im[k]);
        cross += std::hypot(mCrossRe[i], mCrossIm[i]);
        both += std::sqrt(mPowerSub[i] * mPowerMain[i]);
        powerSub += mPowerSub[i];
        powerMain += mPowerMain[i];
    }
    // The quieter one's level: a microphone that is covered up isn't wind. A
    // bin holds the power of its frequency and of the negative one's
    const float level = powerToDb(std::min(powerSub, powerMain) * 2 /
                                  (mBinReference * static_cast<float>(2 * mHop)));
    const float coherence = both > 0 ? cross / both : 1;
    mWind = interpolate(kWindByLevel, level) * interpolate(kWindByCoherence, coherence);
}

void MicNoiseReduction::updateGains(bool stereo) {
    const auto power = [&](size_t k) {
        const auto of = [k](const Mic& mic) {
            return mic.re[k] * mic.re[k] + mic.im[k] * mic.im[k];
        };
        return stereo ? std::max(of(mMics[kSubMic]), of(mMics[kMainMic])) : of(mMics[kMainMic]);
    };
    const size_t bins = mFft.bins();
    float before = power(0), here = before;
    for (size_t k = 0; k < bins; k++) {
        const float after = k + 1 < bins ? power(k + 1) : here;
        // Over the neighbours, as a single bin's power varies much in noise
        const float level = powerToDb((before + here + after) / (3 * mBinReference));
        const float target = std::clamp(level - mHissThresholdDb[k], kHissFloorDb, 0.0f);
        mHissGainDb[k] = target > mHissGainDb[k]
                                 ? target
                                 : mHissGainDb[k] + mHissRelease * (target - mHissGainDb[k]);
        before = here;
        here = after;
    }
}

void MicNoiseReduction::process(const std::array<float*, kMicCount>& blocks, bool stereo) {
    for (size_t m = 0; m < kMicCount; m++) {
        Mic& mic = mMics[m];
        std::copy(mic.input.begin() + mHop, mic.input.end(), mic.input.begin());
        std::copy(blocks[m], blocks[m] + mHop, mic.input.begin() + mHop);
        for (size_t n = 0; n < mFrame.size(); n++) {
            mFrame[n] = mic.input[n] * mWindow[n];
        }
        mFft.forward(mFrame.data(), mic.re.data(), mic.im.data());
    }

    updateWind();
    updateGains(stereo);

    for (size_t m = stereo ? 0 : kMainMic; m < kMicCount; m++) {
        Mic& mic = mMics[m];
        for (size_t k = 0; k < mFft.bins(); k++) {
            const float gain = dbToGain(mHissGainDb[k] + mWind * mWindGainDb[k]);
            mic.re[k] *= gain;
            mic.im[k] *= gain;
        }
        mFft.inverse(mic.re.data(), mic.im.data(), mFrame.data());
        for (size_t n = 0; n < mHop; n++) {
            blocks[m][n] = mic.overlap[n] + mFrame[n] * mWindow[n];
            mic.overlap[n] = mFrame[mHop + n] * mWindow[mHop + n];
        }
    }
}

MicLeveler::MicLeveler(float sampleRate, size_t blockSize)
    : mBlockSize(blockSize),
      mSmoothing(step(kLevelSmoothingMs, blockSize, sampleRate)),
      mRelease(step(kLevelReleaseMs, blockSize, sampleRate)),
      mLimiterRelease(step(kLimiterReleaseMs, blockSize, sampleRate)),
      mHoldBlocks(static_cast<size_t>(kLevelHoldMs * sampleRate / 1000) / blockSize) {
    for (auto& delayed : mDelayed) {
        delayed.resize(blockSize);
    }
}

void MicLeveler::process(const std::array<float*, kMicCount>& blocks, size_t channels) {
    float power = 0, peak = 0;
    for (size_t c = 0; c < channels; c++) {
        float sum = 0;
        for (size_t n = 0; n < mBlockSize; n++) {
            const float sample = blocks[c][n];
            sum += sample * sample;
            peak = std::max(peak, std::abs(sample));
        }
        power = std::max(power, sum / static_cast<float>(mBlockSize));
    }
    mPower += mSmoothing * (power - mPower);

    // A sine's peak is 3 dB above its level
    const float target = interpolate(kLevelGainsDb, powerToDb(2 * mPower));
    if (!mStarted || target < mGainDb) {
        mGainDb = target;
        mHold = mStarted ? mHoldBlocks : 0;
        mStarted = true;
    } else if (mHold > 0) {
        mHold--;
    } else {
        mGainDb += mRelease * (target - mGainDb);
    }

    // The gain moves in a line from the start of a block to its end: at both,
    // it has to be low enough for the block's peak
    const float gain = dbToGain(mGainDb);
    const float highest = gain * std::max(peak, mDelayedPeak);
    mLimiterGain += mLimiterRelease * (1 - mLimiterGain);
    if (highest * mLimiterGain > kCeiling) {
        mLimiterGain = kCeiling / highest;
    }
    const float end = gain * mLimiterGain;
    const float slope = (end - mGain) / static_cast<float>(mBlockSize);
    for (size_t c = 0; c < channels; c++) {
        for (size_t n = 0; n < mBlockSize; n++) {
            const float sample = mDelayed[c][n] * (mGain + slope * static_cast<float>(n + 1));
            mDelayed[c][n] = blocks[c][n];
            blocks[c][n] = sample;
        }
    }
    mGain = end;
    mDelayedPeak = peak;
}

MicTuner::MicTuner(int sampleRate, size_t channels)
    : mChannels(channels),
      mBlockSize(fftSizeFor(sampleRate) / 2),
      mNoiseReduction(static_cast<float>(sampleRate), 2 * mBlockSize),
      mLeveler(static_cast<float>(sampleRate), mBlockSize / kLevelerBlocks),
      mOut(mBlockSize * channels) {
    const auto rate = static_cast<float>(sampleRate);
    for (size_t m = 0; m < kMicCount; m++) {
        for (const EqFilter& filter : kMicEqs[m].filters) {
            if (filter.frequencyHz < kHighestCentre * rate) {
                mFilters[m].push_back(Biquad::peaking(rate, filter));
            }
        }
        const auto highPass = butterworthHighPass(rate, kMicHighPassHz);
        mFilters[m].insert(mFilters[m].end(), highPass.begin(), highPass.end());
        mGains[m] = dbToGain(kMicEqs[m].gainDb);
        mBlocks[m].resize(mBlockSize);
    }
}

size_t MicTuner::latencyFrames() const {
    // A block to gather, the noise reduction's, and the leveler's
    return 2 * mBlockSize + mBlockSize / kLevelerBlocks;
}

void MicTuner::process(const int16_t* in, int16_t* out, size_t frameCount) {
    while (frameCount > 0) {
        const size_t count = std::min(frameCount, mBlockSize - mFill);
        for (size_t n = 0; n < count; n++) {
            for (size_t m = 0; m < kMicCount; m++) {
                mBlocks[m][mFill + n] = static_cast<float>(in[n * kMicCount + m]) / 32768;
            }
        }
        std::copy_n(mOut.begin() + mFill * mChannels, count * mChannels, out);
        in += count * kMicCount;
        out += count * mChannels;
        frameCount -= count;
        mFill += count;
        if (mFill == mBlockSize) {
            processBlock();
            mFill = 0;
        }
    }
}

void MicTuner::processBlock() {
    for (size_t m = 0; m < kMicCount; m++) {
        for (float& sample : mBlocks[m]) {
            sample *= mGains[m];
        }
        for (Biquad& filter : mFilters[m]) {
            filter.process(mBlocks[m].data(), mBlockSize);
        }
    }
    std::array<float*, kMicCount> blocks = {mBlocks[kSubMic].data(), mBlocks[kMainMic].data()};
    mNoiseReduction.process(blocks, mChannels == 2);

    if (mChannels == 1) {
        std::swap(blocks[0], blocks[1]);  // the main one alone
    }
    const size_t levelerBlock = mBlockSize / kLevelerBlocks;
    for (size_t start = 0; start < mBlockSize; start += levelerBlock) {
        mLeveler.process({blocks[0] + start, blocks[1] + start}, mChannels);
    }
    for (size_t n = 0; n < mBlockSize; n++) {
        for (size_t c = 0; c < mChannels; c++) {
            mOut[n * mChannels + c] = static_cast<int16_t>(
                    std::lrint(std::clamp(blocks[c][n] * 32768, -32768.0f, 32767.0f)));
        }
    }
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
