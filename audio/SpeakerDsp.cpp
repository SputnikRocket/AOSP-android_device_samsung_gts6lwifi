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
 * The speakers' tuning (SpeakerTuning.h), as the stock firmware's Sound
 * Booster engine applies it, in the same order: for each speaker, its
 * equalizer, a high-pass filter, a slow boost of quiet passages, the bands'
 * dynamics, the high-pass filter again, a full-band compressor, a peak
 * limiter, and the gain of the volume step. The analysis of the engine gave
 * the structure, the curves, the detectors and the timing; the filters,
 * the FFT and the band splitting are written here, to match.
 */

#include "SpeakerDsp.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

constexpr double kPi = std::numbers::pi;

// The level below which the detectors read silence
constexpr float kFloorDb = -96;

float dbToGain(float db) {
    return std::pow(10.0f, db / 20);
}

float gainToDb(float gain) {
    return gain > 0 ? std::max(20 * std::log10(gain), kFloorDb) : kFloorDb;
}

// The coefficient of a one-pole smoother, moved once a block, that rises
// from 10 to 90 % in the time given
float smoothing(float timeMs, size_t blockSize, float sampleRate) {
    if (timeMs <= 0) {
        return 0;
    }
    return std::exp(-2.2f * static_cast<float>(blockSize) / (sampleRate * timeMs / 1000));
}

// The stock engine's band split: the low bank (its IIR filter bank), with
// three bands of the tuning's twelve and the rest above; then the high bank
// (on its spectra), with the rest below and the other nine bands
const std::vector<float> kLowCrossoversHz = {175, 376, 800};
const std::vector<int> kLowParameters = {0, 1, 2, -1};
const std::vector<float> kHighCrossoversHz = {655, 900, 1250, 1750, 3000, 5000, 7000, 9000, 11000};
const std::vector<int> kHighParameters = {-1, 3, 4, 5, 6, 7, 8, 9, 10, 11};

// The bands' overlap: each side of a crossover, in octaves
constexpr float kTransitionOctaves = 1.0f / 3;

// The fraction of a frequency above a crossover: 0 below the transition, 1
// above, a raised sine between. The bands' fractions, the differences of
// their crossovers', sum to 1.
float above(float frequencyHz, float crossoverHz) {
    if (frequencyHz <= 0) {
        return 0;
    }
    const float x =
            std::clamp(std::log2(frequencyHz / crossoverHz) / kTransitionOctaves, -1.0f, 1.0f);
    return 0.5f + 0.5f * std::sin(static_cast<float>(kPi) / 2 * x);
}

}  // namespace

Biquad Biquad::peaking(float sampleRate, const EqFilter& filter) {
    Biquad biquad;
    const double k = std::tan(kPi * filter.frequencyHz / sampleRate);
    const double q = filter.frequencyHz / filter.bandwidthHz;
    const double v = std::pow(10.0, std::abs(filter.gainDb) / 20.0);
    const double k2 = k * k;
    // The boost's numerator is the cut's denominator
    const double wide = 1 + v * k / q + k2;
    const double narrow = 1 + k / q + k2;
    const double wideLow = 1 - v * k / q + k2;
    const double narrowLow = 1 - k / q + k2;
    const bool boost = filter.gainDb >= 0;
    const double a0 = boost ? narrow : wide;
    biquad.mB0 = (boost ? wide : narrow) / a0;
    biquad.mB1 = 2 * (k2 - 1) / a0;
    biquad.mB2 = (boost ? wideLow : narrowLow) / a0;
    biquad.mA1 = 2 * (k2 - 1) / a0;
    biquad.mA2 = (boost ? narrowLow : wideLow) / a0;
    return biquad;
}

Biquad Biquad::highPass(float sampleRate, float cornerHz, double q) {
    Biquad biquad;
    const double w = 2 * kPi * cornerHz / sampleRate;
    const double alpha = std::sin(w) / (2 * q);
    const double cosw = std::cos(w);
    const double a0 = 1 + alpha;
    biquad.mB0 = (1 + cosw) / 2 / a0;
    biquad.mB1 = -(1 + cosw) / a0;
    biquad.mB2 = (1 + cosw) / 2 / a0;
    biquad.mA1 = -2 * cosw / a0;
    biquad.mA2 = (1 - alpha) / a0;
    return biquad;
}

void Biquad::process(float* samples, size_t count) {
    for (size_t i = 0; i < count; i++) {
        const double x = samples[i];
        const double y = mB0 * x + mZ1;
        mZ1 = mB1 * x - mA1 * y + mZ2;
        mZ2 = mB2 * x - mA2 * y;
        samples[i] = static_cast<float>(y);
    }
}

template <size_t N>
void Biquad::processLanes(const std::array<Biquad*, N>& filters,
                          const std::array<float*, N>& samples, size_t count) {
    // Two lanes to a vector (NEON's float64x2): in double precision, as the
    // filters' recursions need near DC
    static_assert(N % 2 == 0);
    using Double2 = double __attribute__((vector_size(16)));
    constexpr size_t kPairs = N / 2;
    std::array<Double2, kPairs> b0, b1, b2, a1, a2, z1, z2;
    for (size_t v = 0; v < kPairs; v++) {
        const Biquad& f = *filters[2 * v];
        const Biquad& g = *filters[2 * v + 1];
        b0[v] = Double2{f.mB0, g.mB0};
        b1[v] = Double2{f.mB1, g.mB1};
        b2[v] = Double2{f.mB2, g.mB2};
        a1[v] = Double2{f.mA1, g.mA1};
        a2[v] = Double2{f.mA2, g.mA2};
        z1[v] = Double2{f.mZ1, g.mZ1};
        z2[v] = Double2{f.mZ2, g.mZ2};
    }
    for (size_t i = 0; i < count; i++) {
        for (size_t v = 0; v < kPairs; v++) {
            const Double2 x = {samples[2 * v][i], samples[2 * v + 1][i]};
            const Double2 y = b0[v] * x + z1[v];
            z1[v] = b1[v] * x - a1[v] * y + z2[v];
            z2[v] = b2[v] * x - a2[v] * y;
            samples[2 * v][i] = static_cast<float>(y[0]);
            samples[2 * v + 1][i] = static_cast<float>(y[1]);
        }
    }
    for (size_t v = 0; v < kPairs; v++) {
        filters[2 * v]->mZ1 = z1[v][0];
        filters[2 * v + 1]->mZ1 = z1[v][1];
        filters[2 * v]->mZ2 = z2[v][0];
        filters[2 * v + 1]->mZ2 = z2[v][1];
    }
}

template void Biquad::processLanes<kSpeakerCount>(const std::array<Biquad*, kSpeakerCount>&,
                                                  const std::array<float*, kSpeakerCount>&, size_t);

double Biquad::response(float sampleRate, float frequencyHz) const {
    const std::complex<double> z1 = std::polar(1.0, -2 * kPi * frequencyHz / sampleRate);
    const std::complex<double> z2 = z1 * z1;
    return std::abs((mB0 + mB1 * z1 + mB2 * z2) / (1.0 + mA1 * z1 + mA2 * z2));
}

std::array<Biquad, 2> butterworthHighPass(float sampleRate, float cornerHz) {
    // The two pole pairs' quality factors: 1 / (2 cos(pi/8)), 1 / (2 cos(3 pi/8))
    return {Biquad::highPass(sampleRate, cornerHz, 1 / (2 * std::cos(kPi / 8))),
            Biquad::highPass(sampleRate, cornerHz, 1 / (2 * std::cos(3 * kPi / 8)))};
}

float GainCurve::outputDb(float levelDb) const {
    size_t i = 1;
    while (i < count - 1 && levelDb > in[i]) {
        i++;
    }
    // The segment from point i - 1 to point i
    const float slope = (out[i] - out[i - 1]) / (in[i] - in[i - 1]);
    return out[i - 1] + (levelDb - in[i - 1]) * slope;
}

GainCurve bandCurve(int gainDb, int fullScaleDb) {
    const float g = static_cast<float>(gainDb);
    const float t = static_cast<float>(fullScaleDb);
    const float knee = std::min(t - 10, g - 50);
    GainCurve curve;
    curve.in = {-96, -50, -35, -20, 0};
    curve.out = {-96 + std::min(g, 5.0f), knee, std::min(g - 35, knee + (t - knee) / 2),
                 std::min(g - 20, knee + 3 * (t - knee) / 4), t};
    curve.count = 5;
    return curve;
}

Dynamics::Dynamics(Detector detector, float sampleRate, size_t blockSize, bool lookahead)
    : mDetector(detector),
      mSampleRate(sampleRate),
      mBlockSize(blockSize),
      mLookahead(lookahead),
      mDelayed(lookahead ? blockSize : 0),
      // A second of blocks, at 48 kHz
      mPeaks(detector == Detector::kPeakHold ? 200 : 0) {
    reset();
}

void Dynamics::set(const GainCurve& curve, float attackMs, float releaseMs) {
    mCurve = curve;
    mAttack = smoothing(attackMs, mBlockSize, mSampleRate);
    mRelease = smoothing(releaseMs, mBlockSize, mSampleRate);
}

void Dynamics::reset() {
    mGain = 1;
    mNextTarget = 1;
    std::fill(mDelayed.begin(), mDelayed.end(), 0.0f);
    // The engine starts its peak history at half of full scale
    std::fill(mPeaks.begin(), mPeaks.end(), 0.5f);
    mPeakIndex = 0;
    mHeldLevel = 0.5f;
    mHeldPeak = 0.5f;
}

float Dynamics::level(const float* block) {
    if (mDetector == Detector::kRms) {
        double energy = 0;
        for (size_t i = 0; i < mBlockSize; i++) {
            energy += static_cast<double>(block[i]) * block[i];
        }
        return static_cast<float>(std::sqrt(energy / static_cast<double>(mBlockSize)));
    }

    float peak = 0;
    for (size_t i = 0; i < mBlockSize; i++) {
        peak = std::max(peak, std::abs(block[i]));
    }
    if (mDetector == Detector::kPeak) {
        return peak;
    }

    // The largest of the last second's peaks, kept as they come and go:
    // looked for again only when the largest one leaves
    const float leaving = mPeaks[mPeakIndex];
    mPeaks[mPeakIndex] = peak;
    mPeakIndex = (mPeakIndex + 1) % mPeaks.size();
    if (peak >= mHeldPeak) {
        mHeldPeak = peak;
    } else if (leaving == mHeldPeak) {
        mHeldPeak = *std::max_element(mPeaks.begin(), mPeaks.end());
    }
    mHeldLevel = 0.9f * mHeldLevel + 0.1f * mHeldPeak;
    return mHeldLevel;
}

void Dynamics::process(float* block) {
    float target = dbToGain(mCurve.gainDb(gainToDb(level(block))));
    if (mLookahead) {
        // Play the block before, with the lower of the two blocks' gains
        std::swap_ranges(block, block + mBlockSize, mDelayed.begin());
        std::swap(target, mNextTarget);
        target = std::min(target, mNextTarget);
    }
    const float coefficient = target < mGain ? mAttack : mRelease;
    const float gain = target + coefficient * (mGain - target);
    const float step = (gain - mGain) / static_cast<float>(mBlockSize);
    for (size_t i = 0; i < mBlockSize; i++) {
        block[i] *= mGain + step * static_cast<float>(i + 1);
    }
    mGain = gain;
}

Fft::Fft(size_t size) : mSize(size) {
    size_t bits = 0;
    while ((size_t{1} << bits) < size) {
        bits++;
    }
    for (size_t i = 0; i < size; i++) {
        uint32_t reversed = 0;
        for (size_t b = 0; b < bits; b++) {
            reversed |= ((i >> b) & 1) << (bits - 1 - b);
        }
        if (i < reversed) {
            mSwaps.emplace_back(static_cast<uint32_t>(i), reversed);
        }
    }
    // The stages of 8 points and more: half of a stage's length, its twiddles
    for (size_t half = 4; half < size; half *= 2) {
        for (size_t j = 0; j < half; j++) {
            const double angle = -kPi * static_cast<double>(j) / static_cast<double>(half);
            mTwiddleRe.push_back(static_cast<float>(std::cos(angle)));
            mTwiddleIm.push_back(static_cast<float>(std::sin(angle)));
            mTwiddleImInverse.push_back(-mTwiddleIm.back());
        }
    }
}

void Fft::forward(float* re, float* im) const {
    transform(re, im, mTwiddleIm.data(), 1);
}

void Fft::inverse(float* re, float* im) const {
    transform(re, im, mTwiddleImInverse.data(), -1);
    const float scale = 1.0f / static_cast<float>(mSize);
    for (size_t i = 0; i < mSize; i++) {
        re[i] *= scale;
        im[i] *= scale;
    }
}

// Radix 2, decimation in time. The first two stages' twiddles are 1 and -i
// (i for the inverse), so they take no multiplications; the others' are in
// one table, stage after stage, read in order
void Fft::transform(float* re, float* im, const float* twiddleIm, float sign) const {
    for (const auto& [i, j] : mSwaps) {
        std::swap(re[i], re[j]);
        std::swap(im[i], im[j]);
    }
    for (size_t i = 0; i < mSize; i += 2) {
        const float ur = re[i], ui = im[i];
        re[i] = ur + re[i + 1];
        im[i] = ui + im[i + 1];
        re[i + 1] = ur - re[i + 1];
        im[i + 1] = ui - im[i + 1];
    }
    for (size_t i = 0; i < mSize; i += 4) {
        float ur = re[i], ui = im[i];
        re[i] = ur + re[i + 2];
        im[i] = ui + im[i + 2];
        re[i + 2] = ur - re[i + 2];
        im[i + 2] = ui - im[i + 2];
        // Times -i forward, i inverse
        const float vr = sign * im[i + 3];
        const float vi = -sign * re[i + 3];
        ur = re[i + 1];
        ui = im[i + 1];
        re[i + 1] = ur + vr;
        im[i + 1] = ui + vi;
        re[i + 3] = ur - vr;
        im[i + 3] = ui - vi;
    }
    const float* twiddleRe = mTwiddleRe.data();
    for (size_t half = 4; half < mSize; half *= 2) {
        for (size_t start = 0; start < mSize; start += 2 * half) {
            float* __restrict ar = re + start;
            float* __restrict ai = im + start;
            float* __restrict br = ar + half;
            float* __restrict bi = ai + half;
            for (size_t j = 0; j < half; j++) {
                const float vr = br[j] * twiddleRe[j] - bi[j] * twiddleIm[j];
                const float vi = br[j] * twiddleIm[j] + bi[j] * twiddleRe[j];
                br[j] = ar[j] - vr;
                bi[j] = ai[j] - vi;
                ar[j] += vr;
                ai[j] += vi;
            }
        }
        twiddleRe += half;
        twiddleIm += half;
    }
}

RealFft::RealFft(size_t size) : mHalf(size / 2) {
    for (size_t k = 0; k <= size / 4; k++) {
        const double angle = -2 * kPi * static_cast<double>(k) / static_cast<double>(size);
        mWRe.push_back(static_cast<float>(std::cos(angle)));
        mWIm.push_back(static_cast<float>(std::sin(angle)));
    }
}

// The even samples as the real parts, the odd ones as the imaginary parts;
// then each bin k and its mirror m - k from their even and odd halves:
// X[k] = E[k] + W^k O[k], X[m - k] = conj(E[k] - W^k O[k])
void RealFft::forward(const float* samples, float* re, float* im) const {
    const size_t m = mHalf.size();
    for (size_t n = 0; n < m; n++) {
        re[n] = samples[2 * n];
        im[n] = samples[2 * n + 1];
    }
    mHalf.forward(re, im);

    const float r0 = re[0], i0 = im[0];
    re[0] = r0 + i0;
    im[0] = 0;
    re[m] = r0 - i0;
    im[m] = 0;
    for (size_t k = 1; k < m / 2; k++) {
        const size_t j = m - k;
        const float er = 0.5f * (re[k] + re[j]);
        const float ei = 0.5f * (im[k] - im[j]);
        const float orr = 0.5f * (im[k] + im[j]);
        const float oi = 0.5f * (re[j] - re[k]);
        const float tr = mWRe[k] * orr - mWIm[k] * oi;
        const float ti = mWRe[k] * oi + mWIm[k] * orr;
        re[k] = er + tr;
        im[k] = ei + ti;
        re[j] = er - tr;
        im[j] = ti - ei;
    }
    im[m / 2] = -im[m / 2];
}

// The reverse: Z[k] = E[k] + i O[k], with E[k] = (X[k] + conj(X[m - k])) / 2
// and O[k] = (X[k] - conj(X[m - k])) W^-k / 2, then the inverse of the half
// size FFT
void RealFft::inverse(float* re, float* im, float* samples) const {
    const size_t m = mHalf.size();
    {
        const float er = 0.5f * (re[0] + re[m]);
        const float ei = 0.5f * (im[0] - im[m]);
        const float orr = 0.5f * (re[0] - re[m]);
        const float oi = 0.5f * (im[0] + im[m]);
        re[0] = er - oi;
        im[0] = ei + orr;
    }
    for (size_t k = 1; k < m / 2; k++) {
        const size_t j = m - k;
        const float er = 0.5f * (re[k] + re[j]);
        const float ei = 0.5f * (im[k] - im[j]);
        const float dr = 0.5f * (re[k] - re[j]);
        const float di = 0.5f * (im[k] + im[j]);
        const float orr = dr * mWRe[k] + di * mWIm[k];
        const float oi = di * mWRe[k] - dr * mWIm[k];
        re[k] = er - oi;
        im[k] = ei + orr;
        re[j] = er + oi;
        im[j] = orr - ei;
    }
    im[m / 2] = -im[m / 2];
    mHalf.inverse(re, im);
    for (size_t n = 0; n < m; n++) {
        samples[2 * n] = re[n];
        samples[2 * n + 1] = im[n];
    }
}

MultibandCompressor::MultibandCompressor(float sampleRate)
    : mSampleRate(sampleRate),
      mFft(kFftSize),
      mLow(makeBank(kLowCrossoversHz, kLowParameters)),
      mHigh(makeBank(kHighCrossoversHz, kHighParameters)) {
    // Periodic sqrt-Hann: its squares overlap-add to 1 at half overlap
    for (size_t n = 0; n < kFftSize; n++) {
        mWindow[n] = static_cast<float>(std::sin(kPi * static_cast<double>(n) / kFftSize));
    }
}

MultibandCompressor::Bank MultibandCompressor::makeBank(const std::vector<float>& crossoversHz,
                                                        const std::vector<int>& parameters) const {
    const size_t count = crossoversHz.size() + 1;
    std::vector<std::array<float, kBins>> weights(count);
    for (size_t k = 0; k < kBins; k++) {
        const float frequency = static_cast<float>(k) * mSampleRate / kFftSize;
        float below = 1;
        for (size_t b = 0; b < count; b++) {
            const float next = b + 1 < count ? above(frequency, crossoversHz[b]) : 0;
            weights[b][k] = below - next;
            below = next;
        }
    }

    // Each band keeps only the bins it covers: elsewhere its weights are 0
    Bank bank;
    for (size_t b = 0; b < count; b++) {
        Band band;
        band.parameter = parameters[b];
        size_t first = 0;
        while (first < kBins && weights[b][first] == 0) first++;
        size_t end = kBins;
        while (end > first && weights[b][end - 1] == 0) end--;
        band.first = first;
        for (size_t k = first; k < end; k++) {
            band.weights.push_back(weights[b][k]);
            // Measured flat between the crossovers: a band reads a tone
            // anywhere in it at its full level, as stock's wider analysis
            // bands do
            const float measure = std::min(2 * weights[b][k], 1.0f);
            band.measure.push_back(measure * measure);
        }
        bank.push_back(std::move(band));
    }
    return bank;
}

void MultibandCompressor::set(const VolumeStepTuning& step) {
    for (Bank* bank : {&mLow, &mHigh}) {
        for (Band& band : *bank) {
            if (band.parameter == kPass) {
                continue;
            }
            const auto p = static_cast<size_t>(band.parameter);
            band.enabled = step.bandsEnabled;
            band.curve = bandCurve(step.bandGainDb[p], step.bandFullScaleDb[p]);
            band.attack = smoothing(step.bandAttackMs[p], kHop, mSampleRate);
            band.release = smoothing(step.bandReleaseMs[p], kHop, mSampleRate);
        }
    }
}

void MultibandCompressor::reset() {
    mInput.fill(0);
    mOverlap.fill(0);
    for (Bank* bank : {&mLow, &mHigh}) {
        for (Band& band : *bank) {
            band.gain = 1;
        }
    }
}

std::vector<float> MultibandCompressor::gainsDb() const {
    std::vector<float> gains;
    for (const Bank* bank : {&mLow, &mHigh}) {
        for (const Band& band : *bank) {
            gains.push_back(20 * std::log10(band.gain));
        }
    }
    return gains;
}

// Each band's level, from the spectrum's power in it, read as a sine's
// amplitude: a full-scale sine is 0 dB. Then its gain, and the spectrum's.
void MultibandCompressor::apply(Bank& bank) {
    // A sine of amplitude A, windowed, has the power (A N)^2 / 8 in its bins
    constexpr float kScale = 8.0f / (static_cast<float>(kFftSize) * kFftSize);
    mBinGain.fill(0);
    for (Band& band : bank) {
        const float* re = &mRe[band.first];
        const float* im = &mIm[band.first];
        float* binGain = &mBinGain[band.first];
        const size_t count = band.weights.size();
        if (band.parameter != kPass) {
            float target = 1;
            if (band.enabled) {
                float power = 0;
                for (size_t i = 0; i < count; i++) {
                    power += band.measure[i] * (re[i] * re[i] + im[i] * im[i]);
                }
                const float levelDb = gainToDb(std::sqrt(power * kScale));
                target = dbToGain(band.curve.gainDb(levelDb));
            }
            const float coefficient = target < band.gain ? band.attack : band.release;
            band.gain = target + coefficient * (band.gain - target);
        }
        for (size_t i = 0; i < count; i++) {
            binGain[i] += band.weights[i] * band.gain;
        }
    }
    for (size_t k = 0; k < kBins; k++) {
        mRe[k] *= mBinGain[k];
        mIm[k] *= mBinGain[k];
    }
}

void MultibandCompressor::process(float* block) {
    std::copy(mInput.begin() + kHop, mInput.end(), mInput.begin());
    std::copy(block, block + kHop, mInput.end() - kHop);
    for (size_t n = 0; n < kFftSize; n++) {
        mFrame[n] = mInput[n] * mWindow[n];
    }
    mFft.forward(mFrame.data(), mRe.data(), mIm.data());

    apply(mLow);
    apply(mHigh);

    mFft.inverse(mRe.data(), mIm.data(), mFrame.data());
    for (size_t n = 0; n < kFftSize; n++) {
        mOverlap[n] += mFrame[n] * mWindow[n];
    }
    std::copy(mOverlap.begin(), mOverlap.begin() + kHop, block);
    std::copy(mOverlap.begin() + kHop, mOverlap.end(), mOverlap.begin());
    std::fill(mOverlap.end() - kHop, mOverlap.end(), 0.0f);
}

SpeakerChannel::SpeakerChannel(float sampleRate, const SpeakerEq& eq)
    : mHighPassIn(butterworthHighPass(sampleRate, kHighPassHz)),
      mHighPassOut(butterworthHighPass(sampleRate, kHighPassHz)),
      mQuietBoost(Dynamics::Detector::kPeakHold, sampleRate, kBlockFrames, false),
      mBands(sampleRate),
      mCompressor(Dynamics::Detector::kRms, sampleRate, kBlockFrames, false),
      mLimiter(Dynamics::Detector::kPeak, sampleRate, kBlockFrames, true) {
    for (size_t i = 0; i < kEqFilters; i++) {
        mEq[i] = Biquad::peaking(sampleRate, eq[i]);
    }
}

void SpeakerChannel::set(const VolumeStepTuning& step) {
    GainCurve quiet;
    const float boost = std::min<float>(step.quietBoostDb, 15);
    quiet.in = {-96, -20, -15, 12, 15};
    quiet.out = {-96, boost - 20, boost - 15, 12, 15};
    quiet.count = 5;
    mQuietBoost.set(quiet, 100, 500);

    mBands.set(step);

    mCompressorEnabled = step.compressorEnabled;
    const float gain = step.compressorGainDb;
    const float ceiling = step.compressorCeilingDb;
    GainCurve compressor;
    compressor.in = {-96, -70, ceiling - 3 - gain, 0};
    compressor.out = {-96, gain - 70, ceiling - 3, ceiling};
    compressor.count = 4;
    mCompressor.set(compressor, step.compressorAttackMs, step.compressorReleaseMs);

    const float limit = std::min<float>(step.limiterDb, 0);
    GainCurve limiter;
    limiter.in = {-96, limit, 6};
    limiter.out = {-96, limit, limit};
    limiter.count = 3;
    mLimiter.set(limiter, 0, 50);

    mTargetOutputGain = step.outputGainDb <= -100 ? 0 : dbToGain(step.outputGainDb);
}

void SpeakerChannel::process(float* block) {
    for (Biquad& filter : mEq) {
        filter.process(block, kBlockFrames);
    }
    for (Biquad& filter : mHighPassIn) {
        filter.process(block, kBlockFrames);
    }
    processMiddle(block);
    for (Biquad& filter : mHighPassOut) {
        filter.process(block, kBlockFrames);
    }
    processEnd(block);
}

void SpeakerChannel::processLanes(const std::array<SpeakerChannel*, kSpeakerCount>& channels,
                                  const std::array<float*, kSpeakerCount>& blocks) {
    auto filters = [&](auto member, size_t i) {
        std::array<Biquad*, kSpeakerCount> lanes;
        for (size_t c = 0; c < kSpeakerCount; c++) lanes[c] = &(channels[c]->*member)[i];
        Biquad::processLanes(lanes, blocks, kBlockFrames);
    };
    for (size_t i = 0; i < kEqFilters; i++) filters(&SpeakerChannel::mEq, i);
    for (size_t i = 0; i < 2; i++) filters(&SpeakerChannel::mHighPassIn, i);
    for (size_t c = 0; c < kSpeakerCount; c++) channels[c]->processMiddle(blocks[c]);
    for (size_t i = 0; i < 2; i++) filters(&SpeakerChannel::mHighPassOut, i);
    for (size_t c = 0; c < kSpeakerCount; c++) channels[c]->processEnd(blocks[c]);
}

void SpeakerChannel::processMiddle(float* block) {
    mQuietBoost.process(block);
    mBands.process(block);
}

void SpeakerChannel::processEnd(float* block) {
    if (mCompressorEnabled) {
        mCompressor.process(block);
    }
    mLimiter.process(block);

    const float step = (mTargetOutputGain - mOutputGain) / kBlockFrames;
    for (size_t i = 0; i < kBlockFrames; i++) {
        block[i] *= mOutputGain + step * static_cast<float>(i + 1);
    }
    mOutputGain = mTargetOutputGain;
}

void SpeakerChannel::reset() {
    for (Biquad& filter : mEq) filter.reset();
    for (Biquad& filter : mHighPassIn) filter.reset();
    for (Biquad& filter : mHighPassOut) filter.reset();
    mQuietBoost.reset();
    mBands.reset();
    mCompressor.reset();
    mLimiter.reset();
    mOutputGain = mTargetOutputGain;
}

SpeakerTuner::SpeakerTuner(float sampleRate) {
    mChannels.reserve(kSpeakerCount);
    for (const SpeakerEq& eq : kSpeakerEq) {
        mChannels.emplace_back(sampleRate, eq);
    }
}

void SpeakerTuner::reset() {
    for (SpeakerChannel& channel : mChannels) {
        channel.reset();
    }
    for (auto& samples : mIn) samples.fill(0);
    for (auto& samples : mOut) samples.fill(0);
    mFill = 0;
}

void SpeakerTuner::setStep() {
    if (mNextStep != mStep) {
        mStep = mNextStep;
        for (SpeakerChannel& channel : mChannels) {
            channel.set(kVolumeStepTuning[static_cast<size_t>(mStep)]);
        }
    }
}

void SpeakerTuner::processBlock() {
    setStep();
    std::array<SpeakerChannel*, kSpeakerCount> channels;
    std::array<float*, kSpeakerCount> blocks;
    for (size_t c = 0; c < kSpeakerCount; c++) {
        mOut[c] = mIn[c];
        channels[c] = &mChannels[c];
        blocks[c] = mOut[c].data();
    }
    SpeakerChannel::processLanes(channels, blocks);
}

// Each block in is processed when it is complete, and played out while the
// next comes in
void SpeakerTuner::process(int16_t* frames, size_t frameCount, int volumeStep) {
    mNextStep = std::clamp(volumeStep, 0, static_cast<int>(kVolumeSteps) - 1);
    constexpr float kFullScale = -static_cast<float>(std::numeric_limits<int16_t>::min());
    if (mStep < 0) {
        setStep();
    }
    while (frameCount > 0) {
        const size_t count = std::min(frameCount, kBlockFrames - mFill);
        for (size_t i = 0; i < count; i++) {
            for (size_t c = 0; c < kSpeakerCount; c++, frames++) {
                mIn[c][mFill + i] = static_cast<float>(*frames) / kFullScale;
                const float out = std::clamp(std::round(mOut[c][mFill + i] * kFullScale),
                                             -kFullScale, kFullScale - 1);
                *frames = static_cast<int16_t>(out);
            }
        }
        frameCount -= count;
        mFill += count;
        if (mFill == kBlockFrames) {
            processBlock();
            mFill = 0;
        }
    }
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
