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

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

#include "SpeakerDsp.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {
namespace {

constexpr float kRate = 48000;
constexpr size_t kBlock = SpeakerChannel::kBlockFrames;

float db(double gain) {
    return static_cast<float>(20 * std::log10(gain));
}

std::vector<float> sine(float frequencyHz, float amplitude, size_t count) {
    std::vector<float> samples(count);
    for (size_t n = 0; n < count; n++) {
        samples[n] = amplitude * static_cast<float>(std::sin(2 * std::numbers::pi * frequencyHz *
                                                             static_cast<double>(n) / kRate));
    }
    return samples;
}

float peak(const float* samples, size_t count) {
    float result = 0;
    for (size_t i = 0; i < count; i++) result = std::max(result, std::abs(samples[i]));
    return result;
}

// The level of a tone's RMS, in dB of its amplitude: 0 for a full-scale one
float rmsDb(const float* samples, size_t count) {
    double power = 0;
    for (size_t i = 0; i < count; i++) power += static_cast<double>(samples[i]) * samples[i];
    return db(std::sqrt(2 * power / static_cast<double>(count)));
}

// What a tone has besides itself, against the tone, over whole periods of it
float distortionDb(const float* samples, size_t count, float frequencyHz) {
    std::complex<double> bin;
    double power = 0;
    for (size_t n = 0; n < count; n++) {
        const double x = samples[n];
        // Not polar(x, ...): a negative magnitude has no defined result
        bin += x * std::polar(1.0,
                              -2 * std::numbers::pi * frequencyHz * static_cast<double>(n) / kRate);
        power += x * x;
    }
    const double tone = 2 * std::norm(bin) / static_cast<double>(count);
    return db(std::sqrt((power - tone) / tone));
}

// Plays the samples, in whole blocks
template <class Stage>
std::vector<float> play(Stage& stage, std::vector<float> samples) {
    samples.resize(samples.size() / kBlock * kBlock);
    for (size_t i = 0; i < samples.size(); i += kBlock) {
        if constexpr (std::is_same_v<Stage, LowBands>) {
            LowBands::process<1>({&stage}, {&samples[i]});
        } else {
            stage.process(&samples[i]);
        }
    }
    return samples;
}

TEST(SpeakerDspTest, FftRoundTrip) {
    constexpr size_t kSize = 512;
    Fft fft(kSize);
    std::vector<float> re(kSize), im(kSize);
    std::mt19937 random(1);
    std::uniform_real_distribution<float> uniform(-1, 1);
    for (size_t i = 0; i < kSize; i++) {
        re[i] = uniform(random);
        im[i] = uniform(random);
    }
    const std::vector<float> re0 = re, im0 = im;
    fft.forward(re.data(), im.data());
    fft.inverse(re.data(), im.data());
    for (size_t i = 0; i < kSize; i++) {
        EXPECT_NEAR(re[i], re0[i], 1e-5);
        EXPECT_NEAR(im[i], im0[i], 1e-5);
    }
}

// Against a direct DFT, in double precision
TEST(SpeakerDspTest, FftMatchesDft) {
    for (size_t size : {4, 8, 64, 256}) {
        Fft fft(size);
        std::vector<float> re(size), im(size);
        std::mt19937 random(static_cast<unsigned>(size));
        std::uniform_real_distribution<float> uniform(-1, 1);
        for (size_t i = 0; i < size; i++) {
            re[i] = uniform(random);
            im[i] = uniform(random);
        }
        std::vector<std::complex<double>> expected(size);
        for (size_t k = 0; k < size; k++) {
            for (size_t n = 0; n < size; n++) {
                expected[k] += std::complex<double>(re[n], im[n]) *
                               std::polar(1.0, -2 * std::numbers::pi * static_cast<double>(k * n) /
                                                       static_cast<double>(size));
            }
        }
        fft.forward(re.data(), im.data());
        for (size_t k = 0; k < size; k++) {
            EXPECT_NEAR(re[k], expected[k].real(), 1e-4) << size << " " << k;
            EXPECT_NEAR(im[k], expected[k].imag(), 1e-4) << size << " " << k;
        }
    }
}

// The real FFT's bins, against a direct DFT, and back
TEST(SpeakerDspTest, RealFft) {
    constexpr size_t kSize = 512;
    RealFft fft(kSize);
    ASSERT_EQ(fft.bins(), kSize / 2 + 1);
    std::vector<float> samples(kSize), re(fft.bins()), im(fft.bins()), back(kSize);
    std::mt19937 random(5);
    std::uniform_real_distribution<float> uniform(-1, 1);
    for (float& x : samples) x = uniform(random);
    fft.forward(samples.data(), re.data(), im.data());
    for (size_t k = 0; k < fft.bins(); k++) {
        std::complex<double> expected;
        for (size_t n = 0; n < kSize; n++) {
            expected += static_cast<double>(samples[n]) *
                        std::polar(1.0, -2 * std::numbers::pi * static_cast<double>(k * n) /
                                                static_cast<double>(kSize));
        }
        EXPECT_NEAR(re[k], expected.real(), 2e-4) << k;
        EXPECT_NEAR(im[k], expected.imag(), 2e-4) << k;
    }
    fft.inverse(re.data(), im.data(), back.data());
    for (size_t n = 0; n < kSize; n++) {
        EXPECT_NEAR(back[n], samples[n], 1e-5) << n;
    }
}

TEST(SpeakerDspTest, FftOfCosine) {
    constexpr size_t kSize = 64;
    Fft fft(kSize);
    std::vector<float> re(kSize), im(kSize);
    for (size_t n = 0; n < kSize; n++) {
        re[n] = static_cast<float>(
                std::cos(2 * std::numbers::pi * 5 * static_cast<double>(n) / kSize));
    }
    fft.forward(re.data(), im.data());
    for (size_t k = 0; k < kSize; k++) {
        const float expected = k == 5 || k == kSize - 5 ? kSize / 2.0f : 0;
        EXPECT_NEAR(std::hypot(re[k], im[k]), expected, 1e-3) << k;
    }
}

TEST(SpeakerDspTest, Peaking) {
    const Biquad boost = Biquad::peaking(kRate, {157, 166, 5});
    EXPECT_NEAR(db(boost.response(kRate, 157)), 5, 0.01);
    EXPECT_NEAR(db(boost.response(kRate, 10)), 0, 0.1);
    EXPECT_NEAR(db(boost.response(kRate, 10000)), 0, 0.1);
    const Biquad cut = Biquad::peaking(kRate, {3710, 851, -9});
    EXPECT_NEAR(db(cut.response(kRate, 3710)), -9, 0.01);
    EXPECT_NEAR(db(cut.response(kRate, 100)), 0, 0.1);
}

TEST(SpeakerDspTest, HighPass) {
    const std::array<Biquad, 2> filter = butterworthHighPass(kRate, 75);
    auto response = [&](float frequency) {
        return filter[0].response(kRate, frequency) * filter[1].response(kRate, frequency);
    };
    EXPECT_NEAR(db(response(75)), -3.01, 0.02);
    EXPECT_NEAR(db(response(37.5)), -24.1, 0.2);  // 24 dB an octave
    EXPECT_NEAR(db(response(1000)), 0, 0.01);
}

TEST(SpeakerDspTest, BandCurve) {
    // The top step's lowest band: a 1 dB boost, and -12 dB out at full scale
    const GainCurve curve = bandCurve(1, -12);
    EXPECT_FLOAT_EQ(curve.outputDb(-96), -95);
    EXPECT_FLOAT_EQ(curve.outputDb(-50), -49);
    EXPECT_FLOAT_EQ(curve.outputDb(-35), -34);
    EXPECT_FLOAT_EQ(curve.outputDb(-20), -21.25);
    EXPECT_FLOAT_EQ(curve.outputDb(0), -12);
    EXPECT_FLOAT_EQ(curve.outputDb(-10), -16.625);
    // No gain, full scale out: no change
    const GainCurve flat = bandCurve(0, 0);
    for (float level : {-96.0f, -60.0f, -30.0f, -5.0f, 0.0f}) {
        EXPECT_FLOAT_EQ(flat.gainDb(level), 0) << level;
    }
    // Above the last point, the output stays at its level
    EXPECT_FLOAT_EQ(curve.outputDb(6), -12);
}

TEST(SpeakerDspTest, StepTuning) {
    EXPECT_FALSE(kVolumeStepTuning[0].bandsEnabled);
    EXPECT_EQ(kVolumeStepTuning[0].outputGainDb, -100);
    for (size_t step = 1; step < kVolumeSteps; step++) {
        const VolumeStepTuning& tuning = kVolumeStepTuning[step];
        EXPECT_TRUE(tuning.bandsEnabled);
        EXPECT_TRUE(tuning.compressorEnabled);
        EXPECT_EQ(tuning.outputGainDb, 0);
        EXPECT_EQ(tuning.limiterDb, 0);
        for (size_t band = 0; band < kTuningBands; band++) {
            EXPECT_LE(tuning.bandFullScaleDb[band], 0);
            EXPECT_LE(tuning.bandFullScaleDb[band],
                      kVolumeStepTuning[step - 1].bandFullScaleDb[band]);
        }
    }
}

TEST(SpeakerDspTest, VolumeSteps) {
    // The media volume's steps (audio_policy_volumes.xml), in dB
    const std::array<double, kVolumeSteps> volumeDb = {-200, -43,   -38.1, -33.2, -29.4, -25.7,
                                                       -22,  -18.8, -17,   -14.2, -11.5, -10,
                                                       -8,   -5.5,  -2.9,  0};
    for (size_t step = 0; step < kVolumeSteps; step++) {
        const auto gain = static_cast<float>(step == 0 ? 0 : std::pow(10.0, volumeDb[step] / 20));
        EXPECT_EQ(volumeStepFor(gain), static_cast<int>(step)) << volumeDb[step];
    }
    EXPECT_EQ(volumeStepFor(2), 15);
}

TEST(SpeakerDspTest, CrossoverSplits) {
    // Steep each side of the cutoff, and all of the power between the two
    for (const std::vector<double>& dampings :
         {std::vector{0.2096, 0.6872}, std::vector{0.1194, 0.4052, 0.7768}}) {
        for (float frequency : {200.0f, 400.0f, 800.0f}) {
            Crossover crossover(kRate, 400, dampings);
            std::vector<float> low = sine(frequency, 1, 48000);
            std::vector<float> high(low.size());
            Crossover::split<1>({&crossover}, {low.data()}, {high.data()}, low.size());
            const float lowDb = rmsDb(&low[24000], 24000);
            const float highDb = rmsDb(&high[24000], 24000);
            if (frequency == 400) {
                EXPECT_NEAR(lowDb, -3.01, 0.05);
                EXPECT_NEAR(highDb, -3.01, 0.05);
            } else {
                EXPECT_NEAR(frequency < 400 ? lowDb : highDb, 0, 0.05);
                EXPECT_LT(frequency < 400 ? highDb : lowDb, -40);
            }
        }
    }
}

// With no dynamics, the low bands pass every frequency at its level
TEST(SpeakerDspTest, LowBandsReconstruct) {
    for (float frequency : {60.0f, 175.0f, 250.0f, 376.0f, 600.0f, 800.0f, 5000.0f}) {
        LowBands bands(kRate);
        bands.set(kVolumeStepTuning[1]);
        const std::vector<float> tone = play(bands, sine(frequency, 0.5f, kBlock * 200));
        EXPECT_NEAR(rmsDb(&tone[kBlock * 100], kBlock * 100), db(0.5), 0.15) << frequency;
    }
}

// With no dynamics, the high bands' filter is only a delay of a block
TEST(SpeakerDspTest, HighBandsReconstruct) {
    HighBands bands(kRate);
    bands.set(kVolumeStepTuning[1]);
    std::vector<float> in(kBlock * 40);
    std::mt19937 random(2);
    std::uniform_real_distribution<float> uniform(-0.5, 0.5);
    for (float& x : in) x = uniform(random);
    const std::vector<float> out = play(bands, in);
    for (size_t n = kBlock; n < out.size(); n++) {
        ASSERT_NEAR(out[n], in[n - kBlock], 1e-4) << n;
    }
}

// At the top step, a loud tone comes out at its band's level, and a quiet one
// with its gain. The levels are RMS: a full-scale tone's is -3 dB.
TEST(SpeakerDspTest, BandsCompress) {
    const VolumeStepTuning& top = kVolumeStepTuning[kVolumeSteps - 1];
    const auto settled = [&](auto&& bands, float frequency, float amplitude) {
        bands.set(top);
        const std::vector<float> out = play(bands, sine(frequency, amplitude, kBlock * 400));
        return rmsDb(&out[kBlock * 300], kBlock * 100) - 3.01f;  // as RMS
    };
    // Band 1: 175 to 376 Hz; band 7: 3 to 5 kHz
    EXPECT_NEAR(settled(LowBands(kRate), 250, std::sqrt(2.0f)), top.bandFullScaleDb[1], 0.3);
    EXPECT_NEAR(settled(HighBands(kRate), 4000, std::sqrt(2.0f)), top.bandFullScaleDb[7], 0.3);
    EXPECT_NEAR(settled(LowBands(kRate), 250, 0.001f), -63 + top.bandGainDb[1], 0.3);
    EXPECT_NEAR(settled(HighBands(kRate), 4000, 0.001f), -63 + top.bandGainDb[7], 0.3);

    // At a crossover each band has half the power: both are held down further
    LowBands low(kRate);
    settled(low, 376, 1);
    HighBands high(kRate);
    settled(high, 3000, 1);
    const float level = -6;
    EXPECT_LT(level + low.gainsDb()[1], top.bandFullScaleDb[1]);
    EXPECT_LT(level + low.gainsDb()[2], top.bandFullScaleDb[2]);
    EXPECT_LT(level + high.gainsDb()[3], top.bandFullScaleDb[6]);
    EXPECT_LT(level + high.gainsDb()[4], top.bandFullScaleDb[7]);
}

// Loud bass stays clean at every step: the gains follow its level, not its
// waveform. Stock's engine has less than 0.7 % of distortion on these.
TEST(SpeakerDspTest, LoudBassIsClean) {
    for (size_t step = 13; step < kVolumeSteps; step++) {
        for (float frequency : {75.0f, 90.0f, 150.0f, 240.0f}) {
            SpeakerChannel channel(kRate, kSpeakerEq[0]);
            channel.set(kVolumeStepTuning[step]);
            const std::vector<float> out = play(channel, sine(frequency, 1, 96000));
            EXPECT_LT(distortionDb(&out[64000], 32000, frequency), -40)
                    << "step " << step << ", " << frequency << " Hz";
        }
    }
}

// A held-down band's first loud block is not above full scale
TEST(SpeakerDspTest, QuietBoostHoldsPeaks) {
    Dynamics boost(Dynamics::Detector::kPeakHold, kRate, kBlock, false);
    GainCurve curve;
    curve.in = {-96, 0};
    curve.out = {-93, 3};
    boost.set(curve, 100, 500);
    std::vector<float> samples = sine(1000, 0.01f, kBlock * 400);
    const std::vector<float> loud = sine(1000, 1, kBlock * 4);
    samples.insert(samples.end(), loud.begin(), loud.end());
    samples = play(boost, samples);
    EXPECT_NEAR(peak(&samples[kBlock * 390], kBlock * 10), 0.01 * std::pow(10, 0.15), 1e-3);
    EXPECT_LE(peak(&samples[kBlock * 401], kBlock * 3), 1.0001f);
}

TEST(SpeakerDspTest, LimiterHoldsPeaks) {
    Dynamics limiter(Dynamics::Detector::kPeak, kRate, kBlock, true);
    GainCurve curve;
    limiter.set(curve, 0, 50);
    std::vector<float> samples(kBlock * 200);
    std::mt19937 random(3);
    std::uniform_real_distribution<float> uniform(-1, 1);
    for (size_t n = 0; n < samples.size(); n++) {
        // Bursts up to 12 dB over full scale
        samples[n] = uniform(random) * ((n / 3000) % 2 ? 4.0f : 0.3f);
    }
    for (size_t i = 0; i < samples.size(); i += kBlock) limiter.process(&samples[i]);
    EXPECT_LE(peak(samples.data(), samples.size()), 1.0001f);
}

// The channel plays an impulse its latency late
TEST(SpeakerDspTest, ChannelLatency) {
    SpeakerChannel channel(kRate, kSpeakerEq[0]);
    channel.set(kVolumeStepTuning[1]);
    std::vector<float> samples(kBlock * 12);
    samples[0] = 0.5f;
    for (size_t i = 0; i < samples.size(); i += kBlock) channel.process(&samples[i]);
    const auto loudest = std::max_element(samples.begin(), samples.end(), [](float a, float b) {
        return std::abs(a) < std::abs(b);
    });
    const auto delay = static_cast<size_t>(loudest - samples.begin());
    EXPECT_GE(delay, SpeakerChannel::kLatencyFrames);
    EXPECT_LE(delay, SpeakerChannel::kLatencyFrames + 16);
}

// The four speakers run in lockstep exactly as each would on its own
TEST(SpeakerDspTest, LanesMatchChannels) {
    std::vector<SpeakerChannel> lanes, alone;
    for (size_t c = 0; c < kSpeakerCount; c++) {
        lanes.emplace_back(kRate, kSpeakerEq[c]);
        alone.emplace_back(kRate, kSpeakerEq[c]);
    }
    std::mt19937 random(4);
    std::uniform_real_distribution<float> uniform(-1, 1);
    for (size_t i = 0; i < 64; i++) {
        const VolumeStepTuning& step = kVolumeStepTuning[(i / 8) % kVolumeSteps];
        std::array<std::array<float, kBlock>, kSpeakerCount> a, b;
        std::array<SpeakerChannel*, kSpeakerCount> channels;
        std::array<float*, kSpeakerCount> blocks;
        for (size_t c = 0; c < kSpeakerCount; c++) {
            for (float& x : a[c]) x = uniform(random) * (i % 3 ? 0.2f : 1.5f);
            b[c] = a[c];
            lanes[c].set(step);
            alone[c].set(step);
            channels[c] = &lanes[c];
            blocks[c] = a[c].data();
            alone[c].process(b[c].data());
        }
        SpeakerChannel::processLanes(channels, blocks);
        for (size_t c = 0; c < kSpeakerCount; c++) {
            ASSERT_EQ(a[c], b[c]) << "block " << i << ", speaker " << c;
        }
    }
}

TEST(SpeakerDspTest, TunerSilenceAndFullScale) {
    SpeakerTuner tuner(kRate);
    std::vector<float> frames(kSpeakerCount * 4800, 0);
    tuner.process(frames.data(), 4800, 15);
    EXPECT_TRUE(std::all_of(frames.begin(), frames.end(), [](float s) { return s == 0; }));

    // A full-scale tone on every speaker, in uneven writes
    const std::vector<float> tone = sine(440, 1, 48000);
    std::vector<float> out;
    size_t written = 0;
    for (size_t count : {100, 1000, 333, 4800}) {
        while (written + count <= tone.size()) {
            std::vector<float> chunk(kSpeakerCount * count);
            for (size_t i = 0; i < count; i++) {
                for (size_t c = 0; c < kSpeakerCount; c++) {
                    chunk[i * kSpeakerCount + c] = tone[written + i];
                }
            }
            tuner.process(chunk.data(), count, 15);
            out.insert(out.end(), chunk.begin(), chunk.end());
            written += count;
            if (written > 24000) break;
        }
    }
    float peakOut = 0;
    for (float s : out) peakOut = std::max(peakOut, std::abs(s));
    EXPECT_GT(peakOut, 0.25f);  // the compressor's ceiling, -4 dB, less the bands'
    EXPECT_LE(peakOut, 1);

    // Step 0 is silence
    std::vector<float> chunk(kSpeakerCount * 4800, 0.3f);
    tuner.process(chunk.data(), 4800, 0);
    tuner.process(chunk.data(), 4800, 0);
    EXPECT_TRUE(std::all_of(chunk.begin() + kSpeakerCount * 1024, chunk.end(),
                            [](float s) { return s == 0; }));
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
