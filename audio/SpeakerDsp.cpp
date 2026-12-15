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
    // In locals, so that the lanes' recursions stay in registers, side by side
    std::array<double, N> b0, b1, b2, a1, a2, z1, z2;
    for (size_t c = 0; c < N; c++) {
        b0[c] = filters[c]->mB0;
        b1[c] = filters[c]->mB1;
        b2[c] = filters[c]->mB2;
        a1[c] = filters[c]->mA1;
        a2[c] = filters[c]->mA2;
        z1[c] = filters[c]->mZ1;
        z2[c] = filters[c]->mZ2;
    }
    for (size_t i = 0; i < count; i++) {
        for (size_t c = 0; c < N; c++) {
            const double x = samples[c][i];
            const double y = b0[c] * x + z1[c];
            z1[c] = b1[c] * x - a1[c] * y + z2[c];
            z2[c] = b2[c] * x - a2[c] * y;
            samples[c][i] = static_cast<float>(y);
        }
    }
    for (size_t c = 0; c < N; c++) {
        filters[c]->mZ1 = z1[c];
        filters[c]->mZ2 = z2[c];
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

Fft::Fft(size_t size) : mSize(size), mTwiddles(size / 2), mBitReversed(size) {
    for (size_t k = 0; k < size / 2; k++) {
        mTwiddles[k] = std::polar(1.0f, static_cast<float>(-2 * kPi * static_cast<double>(k) /
                                                           static_cast<double>(size)));
    }
    size_t bits = 0;
    while ((size_t{1} << bits) < size) {
        bits++;
    }
    for (size_t i = 0; i < size; i++) {
        uint32_t reversed = 0;
        for (size_t b = 0; b < bits; b++) {
            reversed |= ((i >> b) & 1) << (bits - 1 - b);
        }
        mBitReversed[i] = reversed;
    }
}

void Fft::transform(std::complex<float>* data, bool inverse) const {
    for (size_t i = 0; i < mSize; i++) {
        if (i < mBitReversed[i]) {
            std::swap(data[i], data[mBitReversed[i]]);
        }
    }
    for (size_t length = 2; length <= mSize; length *= 2) {
        const size_t half = length / 2;
        const size_t stride = mSize / length;
        for (size_t start = 0; start < mSize; start += length) {
            for (size_t j = 0; j < half; j++) {
                const std::complex<float> w = mTwiddles[j * stride];
                const float wi = inverse ? -w.imag() : w.imag();
                const std::complex<float> u = data[start + j];
                const std::complex<float> x = data[start + j + half];
                // Written out: std::complex's product checks for infinities
                const std::complex<float> v(x.real() * w.real() - x.imag() * wi,
                                            x.real() * wi + x.imag() * w.real());
                data[start + j] = u + v;
                data[start + j + half] = u - v;
            }
        }
    }
}

void Fft::inverse(std::complex<float>* data) const {
    transform(data, true);
    const float scale = 1.0f / static_cast<float>(mSize);
    for (size_t i = 0; i < mSize; i++) {
        data[i] *= scale;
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
        const std::complex<float>* spectrum = &mSpectrum[band.first];
        float* binGain = &mBinGain[band.first];
        const size_t count = band.weights.size();
        if (band.parameter != kPass) {
            float target = 1;
            if (band.enabled) {
                float power = 0;
                for (size_t i = 0; i < count; i++) {
                    power += band.measure[i] * std::norm(spectrum[i]);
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
        mSpectrum[k] *= mBinGain[k];
    }
}

void MultibandCompressor::process(float* block) {
    std::copy(mInput.begin() + kHop, mInput.end(), mInput.begin());
    std::copy(block, block + kHop, mInput.end() - kHop);
    for (size_t n = 0; n < kFftSize; n++) {
        mSpectrum[n] = mInput[n] * mWindow[n];
    }
    mFft.forward(mSpectrum.data());

    apply(mLow);
    apply(mHigh);
    // A real signal's spectrum: the negative frequencies mirror the positive
    for (size_t k = 1; k < kFftSize / 2; k++) {
        mSpectrum[kFftSize - k] = std::conj(mSpectrum[k]);
    }

    mFft.inverse(mSpectrum.data());
    for (size_t n = 0; n < kFftSize; n++) {
        mOverlap[n] += mSpectrum[n].real() * mWindow[n];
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
