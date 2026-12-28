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

#include "MicTuning.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {
namespace {

constexpr int kRate = 48000;

using Signal = std::vector<double>;

double dbToGain(double db) {
    return std::pow(10, db / 20);
}

Signal sine(double frequencyHz, double levelDb, size_t count, int rate = kRate) {
    Signal samples(count);
    for (size_t n = 0; n < count; n++) {
        samples[n] = dbToGain(levelDb) *
                     std::sin(2 * std::numbers::pi * frequencyHz * static_cast<double>(n) / rate);
    }
    return samples;
}

Signal noise(unsigned seed, double levelDb, size_t count) {
    std::mt19937 random(seed);
    std::normal_distribution<double> normal(0, dbToGain(levelDb));
    Signal samples(count);
    std::generate(samples.begin(), samples.end(), [&] { return normal(random); });
    return samples;
}

// Noise of low frequencies, as wind makes
Signal rumble(unsigned seed, double levelDb, size_t count) {
    Signal samples = noise(seed, 0, count);
    double first = 0, second = 0, power = 0;
    for (double& sample : samples) {
        first += 0.02 * (sample - first);
        second += 0.02 * (first - second);
        sample = second;
        power += sample * sample;
    }
    const double gain = dbToGain(levelDb) / std::sqrt(power / static_cast<double>(count));
    for (double& sample : samples) sample *= gain;
    return samples;
}

// The tuning's output, in periods of a size that isn't a multiple of its blocks
std::vector<int16_t> tune(MicTuner& tuner, size_t channels, const Signal& sub, const Signal& main,
                          size_t period = 441) {
    std::vector<int16_t> in;
    for (size_t n = 0; n < sub.size(); n++) {
        for (double sample : {sub[n], main[n]}) {
            in.push_back(static_cast<int16_t>(
                    std::lrint(std::clamp(sample * 32768, -32768.0, 32767.0))));
        }
    }
    std::vector<int16_t> out(sub.size() * channels);
    for (size_t n = 0; n < sub.size(); n += period) {
        tuner.process(&in[n * kMicCount], &out[n * channels], std::min(period, sub.size() - n));
    }
    return out;
}

// The peak of a sine with the power of a channel's samples (dB), from
// begin to end
double levelDb(const std::vector<int16_t>& samples, size_t channels, size_t channel, size_t begin,
               size_t end) {
    double power = 0;
    for (size_t n = begin; n < end; n++) {
        const double sample = samples[n * channels + channel] / 32768.0;
        power += sample * sample;
    }
    return 10 * std::log10(2 * power / static_cast<double>(end - begin) + 1e-12);
}

// The levels that stock's library plays tones of 1 kHz at
TEST(MicTuningTest, LevelsAreStocks) {
    constexpr struct {
        double in, out;
    } kLevels[] = {{-60, -28.7}, {-50, -19.1}, {-40, -12.9}, {-30, -9.5}, {-20, -6.7}, {-10, -5.2}};
    for (const auto& level : kLevels) {
        MicTuner tuner(kRate, 2);
        const Signal tone = sine(1000, level.in, kRate * 3 / 2);
        const auto out = tune(tuner, 2, tone, tone);
        for (size_t channel : {kSubMic, kMainMic}) {
            EXPECT_NEAR(levelDb(out, 2, channel, kRate, kRate * 3 / 2), level.out, 1.5)
                    << level.in << " dB, microphone " << channel;
        }
    }
}

TEST(MicTuningTest, CutsTheMicrophonesResonance) {
    const auto play = [](double frequencyHz) {
        MicTuner tuner(kRate, 1);
        const Signal tone = sine(frequencyHz, -50, kRate);
        return levelDb(tune(tuner, 1, tone, tone), 1, 0, kRate / 2, kRate);
    };
    EXPECT_LT(play(11000), play(1000) - 10);
}

// As stock does: loud sound is turned down at once, and quiet sound after it
// comes up again only after a second
TEST(MicTuningTest, GainFallsAtOnceAndRisesLate) {
    Signal tone = sine(1000, -45, 4 * kRate);
    for (size_t n = kRate; n < kRate * 3 / 2; n++) tone[n] *= dbToGain(35);
    MicTuner tuner(kRate, 1);
    const auto out = tune(tuner, 1, tone, tone);
    const auto level = [&](double seconds) {
        const auto begin = static_cast<size_t>(seconds * kRate);
        return levelDb(out, 1, 0, begin, begin + kRate / 20);
    };
    const double quiet = level(0.9);
    EXPECT_NEAR(level(1.1), -6, 3);
    EXPECT_LT(level(1.6), quiet - 20);
    EXPECT_LT(level(2.4), quiet - 20);
    EXPECT_NEAR(level(3.9), quiet, 1);
}

TEST(MicTuningTest, NeverPlaysAboveTheCeiling) {
    // Bursts of full scale out of silence, where the gain is at its highest
    Signal burst = sine(700, 0, 3 * kRate);
    for (size_t n = 0; n < burst.size(); n++) {
        if (n % 30011 > 500) burst[n] = 0;
    }
    for (size_t channels : {1, 2}) {
        MicTuner tuner(kRate, channels);
        const auto out = tune(tuner, channels, burst, burst);
        const auto [low, high] = std::minmax_element(out.begin(), out.end());
        const int ceiling = static_cast<int>(MicLeveler::kCeiling * 32768) + 1;
        EXPECT_LE(*high, ceiling);
        EXPECT_GE(*low, -ceiling);
        EXPECT_GT(*high, ceiling / 4);
    }
}

// Runs the noise reduction alone: the gain (dB) that it applies overall
double reductionDb(const Signal& sub, const Signal& main, float* wind) {
    constexpr size_t kHop = 256;
    MicNoiseReduction reduction(kRate, 2 * kHop);
    double before = 0, after = 0;
    for (size_t start = 0; start + kHop <= sub.size(); start += kHop) {
        std::vector<float> a(sub.begin() + start, sub.begin() + start + kHop);
        std::vector<float> b(main.begin() + start, main.begin() + start + kHop);
        const bool measured = start > sub.size() / 2;
        for (float sample : b) before += measured ? sample * sample : 0;
        reduction.process({a.data(), b.data()}, true);
        for (float sample : b) after += measured ? sample * sample : 0;
    }
    *wind = reduction.wind();
    return 10 * std::log10(after / before);
}

TEST(MicTuningTest, LowersHissOnly) {
    float wind;
    EXPECT_LT(reductionDb(noise(1, -100, kRate), noise(2, -100, kRate), &wind), -10);
    EXPECT_EQ(wind, 0);
    EXPECT_NEAR(reductionDb(noise(1, -50, kRate), noise(2, -50, kRate), &wind), 0, 0.5);
}

TEST(MicTuningTest, TellsWindFromSound) {
    const Signal a = rumble(1, -25, 2 * kRate);
    const Signal b = rumble(2, -25, 2 * kRate);
    float wind;
    // On each microphone on its own
    EXPECT_LT(reductionDb(a, b, &wind), -8);
    EXPECT_GT(wind, 0.8);
    // The same on both, and on one that is covered up
    EXPECT_NEAR(reductionDb(a, a, &wind), 0, 0.2);
    Signal covered = a;
    for (double& sample : covered) sample *= 0.1;
    EXPECT_NEAR(reductionDb(covered, a, &wind), 0, 0.2);
    // One that doesn't work
    EXPECT_NEAR(reductionDb(Signal(a.size()), a, &wind), 0, 0.2);
}

TEST(MicTuningTest, MonoIsTheMainMicrophone) {
    MicTuner tuner(kRate, 1);
    const auto out = tune(tuner, 1, sine(1000, -20, kRate), Signal(kRate));
    EXPECT_TRUE(std::all_of(out.begin(), out.end(), [](int16_t sample) { return sample == 0; }));
}

// The latency reported is the tone burst's, at each of the stream's rates
TEST(MicTuningTest, LatencyAtEachRate) {
    for (int rate : {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000}) {
        MicTuner tuner(rate, 1);
        EXPECT_LT(tuner.latencyFrames() * 1000, static_cast<size_t>(rate) * 20) << rate;
        const auto count = static_cast<size_t>(rate);
        const size_t start = count / 2;
        Signal tone = sine(1000, -20, count, rate);
        std::fill(tone.begin(), tone.begin() + start, 0);
        const auto out = tune(tuner, 1, tone, tone);
        const auto begin = std::find_if(out.begin(), out.end(),
                                        [](int16_t sample) { return std::abs(sample) > 4000; });
        EXPECT_NEAR(static_cast<double>(begin - out.begin()),
                    static_cast<double>(start + tuner.latencyFrames()), rate / 500.0)
                << rate;
    }
}

TEST(MicTuningTest, PeriodsDontMatter) {
    const Signal a = noise(1, -40, kRate / 2);
    const Signal b = noise(2, -40, kRate / 2);
    MicTuner first(kRate, 2), second(kRate, 2);
    EXPECT_EQ(tune(first, 2, a, b, 960), tune(second, 2, a, b, 7));
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
