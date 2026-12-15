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
    for (float level : {-96.0f, -60.0f, -30.0f, -5.0f, 0.0f, 3.0f}) {
        EXPECT_FLOAT_EQ(flat.gainDb(level), 0) << level;
    }
}

TEST(SpeakerDspTest, StepTuning) {
    EXPECT_FALSE(kVolumeStepTuning[0].bandsEnabled);
    EXPECT_EQ(kVolumeStepTuning[0].outputGainDb, -100);
    for (size_t step = 1; step < kVolumeSteps; step++) {
        const VolumeStepTuning& tuning = kVolumeStepTuning[step];
        EXPECT_TRUE(tuning.bandsEnabled);
        EXPECT_TRUE(tuning.compressorEnabled);
        EXPECT_EQ(tuning.outputGainDb, 0);
        // Stock's 0 dB, but -3 dB at the two top steps, where the speakers rattled
        EXPECT_EQ(tuning.limiterDb, step >= 14 ? -3 : 0);
        // Stock's caps, but the bass's lower from step 13, where they strained
        if (step >= 13) {
            const int lower = 2 * (static_cast<int>(step) - 12);
            EXPECT_EQ(tuning.bandFullScaleDb[0], kVolumeStepTuning[12].bandFullScaleDb[0] - lower);
            EXPECT_EQ(tuning.bandFullScaleDb[1], kVolumeStepTuning[12].bandFullScaleDb[1] - lower);
            EXPECT_EQ(tuning.bandFullScaleDb[2],
                      kVolumeStepTuning[12].bandFullScaleDb[2] - lower / 2);
            EXPECT_EQ(tuning.bandFullScaleDb[3],
                      kVolumeStepTuning[12].bandFullScaleDb[3] - lower / 2);
        }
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

// With no dynamics, the bands put the signal back together, a block late
TEST(SpeakerDspTest, BandsReconstruct) {
    MultibandCompressor bands(kRate);
    bands.set(kVolumeStepTuning[1]);
    std::vector<float> in(kBlock * 40);
    std::mt19937 random(2);
    std::uniform_real_distribution<float> uniform(-0.5, 0.5);
    for (float& x : in) x = uniform(random);
    std::vector<float> out = in;
    for (size_t i = 0; i < out.size(); i += kBlock) bands.process(&out[i]);
    for (size_t n = 2 * kBlock; n < out.size(); n++) {
        ASSERT_NEAR(out[n], in[n - kBlock], 1e-4) << n;
    }
}

// At the top step, a full-scale tone comes out at its band's level
TEST(SpeakerDspTest, BandsCompress) {
    const VolumeStepTuning& top = kVolumeStepTuning[kVolumeSteps - 1];
    MultibandCompressor bands(kRate);
    bands.set(top);
    std::vector<float> tone = sine(4000, 1, kBlock * 400);  // band 7: 3 to 5 kHz
    for (size_t i = 0; i < tone.size(); i += kBlock) bands.process(&tone[i]);
    const float outDb = db(peak(&tone[tone.size() - 4 * kBlock], 4 * kBlock));
    EXPECT_NEAR(outDb, top.bandFullScaleDb[7], 0.5);

    // A quiet tone gets the band's gain
    bands.reset();
    std::vector<float> quiet = sine(4000, 0.001f, kBlock * 400);  // -60 dB
    for (size_t i = 0; i < quiet.size(); i += kBlock) bands.process(&quiet[i]);
    EXPECT_NEAR(db(peak(&quiet[quiet.size() - 4 * kBlock], 4 * kBlock)) + 60, top.bandGainDb[7],
                0.5);

    // A tone at a crossover is read in full by the bands each side
    bands.reset();
    std::vector<float> edge = sine(3000, 1, kBlock * 400);
    for (size_t i = 0; i < edge.size(); i += kBlock) bands.process(&edge[i]);
    const std::vector<float> gains = bands.gainsDb();      // low bank (4), then high (10)
    EXPECT_NEAR(gains[4 + 4], top.bandFullScaleDb[6], 1);  // band 6: 1.75 to 3 kHz
    EXPECT_NEAR(gains[4 + 5], top.bandFullScaleDb[7], 1);
}

TEST(SpeakerDspTest, LimiterHoldsPeaks) {
    Dynamics limiter(Dynamics::Detector::kPeak, kRate, kBlock, true);
    GainCurve curve;
    curve.in = {-96, 0, 6};
    curve.out = {-96, 0, 0};
    curve.count = 3;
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
    std::vector<int16_t> frames(kSpeakerCount * 4800, 0);
    tuner.process(frames.data(), 4800, 15);
    EXPECT_TRUE(std::all_of(frames.begin(), frames.end(), [](int16_t s) { return s == 0; }));

    // A full-scale tone on every speaker, in uneven writes
    const std::vector<float> tone = sine(440, 1, 48000);
    std::vector<int16_t> out;
    size_t written = 0;
    for (size_t count : {100, 1000, 333, 4800}) {
        while (written + count <= tone.size()) {
            std::vector<int16_t> chunk(kSpeakerCount * count);
            for (size_t i = 0; i < count; i++) {
                for (size_t c = 0; c < kSpeakerCount; c++) {
                    chunk[i * kSpeakerCount + c] =
                            static_cast<int16_t>(std::lround(tone[written + i] * 32767));
                }
            }
            tuner.process(chunk.data(), count, 15);
            out.insert(out.end(), chunk.begin(), chunk.end());
            written += count;
            if (written > 24000) break;
        }
    }
    int peakOut = 0;
    for (int16_t s : out) peakOut = std::max(peakOut, std::abs(static_cast<int>(s)));
    EXPECT_GT(peakOut, 8000);  // the compressor's ceiling, -4 dB, less the bands'
    EXPECT_LE(peakOut, 32767);

    // Step 0 is silence
    std::vector<int16_t> chunk(kSpeakerCount * 4800, 10000);
    tuner.process(chunk.data(), 4800, 0);
    tuner.process(chunk.data(), 4800, 0);
    EXPECT_TRUE(std::all_of(chunk.begin() + kSpeakerCount * 1024, chunk.end(),
                            [](int16_t s) { return s == 0; }));
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
