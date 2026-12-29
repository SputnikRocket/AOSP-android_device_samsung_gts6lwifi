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
#include <complex>
#include <functional>
#include <numbers>
#include <optional>
#include <random>
#include <tuple>
#include <utility>
#include <vector>

#include "SurroundSound.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {
namespace {

using Mode = SurroundSound::Mode;
using Output = SurroundSound::Output;
using Content = SurroundSound::Content;

constexpr float kRate = 48000;
constexpr size_t kSecond = 48000;

struct Stereo {
    std::vector<float> left, right;
    explicit Stereo(size_t count) : left(count), right(count) {}
    size_t size() const { return left.size(); }
};

// A sound of any number of channels, one after the other
using Channels = std::vector<std::vector<float>>;

float db(double gain) {
    return static_cast<float>(20 * std::log10(std::max(gain, 1e-9)));
}

float rms(const std::vector<float>& x, size_t from, size_t to) {
    double sum = 0;
    for (size_t i = from; i < to; i++) sum += static_cast<double>(x[i]) * x[i];
    return static_cast<float>(std::sqrt(sum / static_cast<double>(to - from)));
}

// Noise that falls by 3 dB an octave (Kellet's filter)
std::vector<float> pinkNoise(size_t count, float amplitude, unsigned seed) {
    std::mt19937 random(seed);
    std::normal_distribution<float> normal(0, 1);
    std::vector<float> x(count);
    float b0 = 0, b1 = 0, b2 = 0;
    for (float& sample : x) {
        const float white = normal(random);
        b0 = 0.99765f * b0 + white * 0.0990460f;
        b1 = 0.96300f * b1 + white * 0.2965164f;
        b2 = 0.57000f * b2 + white * 1.0526913f;
        sample = b0 + b1 + b2 + white * 0.1848f;
    }
    const float scale = amplitude / rms(x, 0, count);
    for (float& sample : x) sample *= scale;
    return x;
}

// The sound out of it, in pieces of a size that doesn't fit its blocks,
// moved back by its delay
Channels play(SurroundSound& surround, const Channels& in, size_t piece = 960) {
    const size_t channelsIn = in.size();
    const size_t channelsOut = surround.outputChannels();
    const size_t count = in[0].size();
    std::vector<float> from(count * channelsIn), to(count * channelsOut);
    for (size_t i = 0; i < count; i++) {
        for (size_t c = 0; c < channelsIn; c++) from[i * channelsIn + c] = in[c][i];
    }
    for (size_t i = 0; i < count; i += piece) {
        surround.process(&from[i * channelsIn], &to[i * channelsOut], std::min(piece, count - i));
    }
    const size_t delay = surround.latencyFrames();
    Channels out(channelsOut, std::vector<float>(count - delay));
    for (size_t i = 0; i < count - delay; i++) {
        for (size_t c = 0; c < channelsOut; c++) out[c][i] = to[(i + delay) * channelsOut + c];
    }
    return out;
}

// The same in stereo: of the four corners, what comes from the left and from
// the right in all, over two, as loud as one of two that play the same
Stereo play(SurroundSound& surround, const Stereo& in, size_t piece = 960) {
    const Channels out = play(surround, Channels{in.left, in.right}, piece);
    Stereo sides(out[0].size());
    if (out.size() == kStereoChannelCount) {
        sides.left = out[0];
        sides.right = out[1];
        return sides;
    }
    for (size_t i = 0; i < sides.size(); i++) {
        sides.left[i] = (out[kTopLeft][i] + out[kBottomLeft][i]) / 2;
        sides.right[i] = (out[kTopRight][i] + out[kBottomRight][i]) / 2;
    }
    return sides;
}

SurroundSound make(Mode mode, Output output, Content content = Content::kUnknown, float gain = 1,
                   size_t inputChannels = kStereoChannelCount) {
    SurroundSound surround(kRate, inputChannels);
    surround.setMode(mode);
    surround.setOutput(output);
    surround.setContent(content, gain);
    surround.setEnabled(true);
    surround.reset();
    return surround;
}

// The amplitude and phase of a sine in the sound
std::complex<double> tone(const std::vector<float>& x, float hz, size_t from, size_t to) {
    std::complex<double> sum;
    double weights = 0;
    for (size_t i = from; i < to; i++) {
        const double w = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * static_cast<double>(i - from) /
                                              static_cast<double>(to - from));
        sum += w * x[i] *
               std::polar(1.0, -2 * std::numbers::pi * hz * static_cast<double>(i) / kRate);
        weights += w;
    }
    return 2.0 * sum / weights;
}

TEST(SurroundSoundTest, OffIsUntouched) {
    for (Output output : {Output::kHeadphones, Output::kSpeakersWide}) {
        SurroundSound surround(kRate);
        surround.setOutput(output);
        std::vector<float> in(2000), out(1000 * surround.outputChannels());
        std::mt19937 random(1);
        std::uniform_real_distribution<float> uniform(-1, 1);
        for (float& x : in) x = uniform(random);
        for (float& x : out) x = uniform(random);
        const std::vector<float> before = out;
        surround.process(in.data(), out.data(), 1000);
        EXPECT_EQ(out, before);
        EXPECT_EQ(surround.latencyFrames(), 0u);
    }
}

// A voice in the middle comes out the same in both channels, with its
// spectrum: only its level changes, and the presence a voice gets
TEST(SurroundSoundTest, MiddleStaysInTheMiddle) {
    for (Output output : {Output::kHeadphones, Output::kSpeakersWide, Output::kSpeakersNarrow}) {
        SurroundSound surround = make(Mode::kMusic, output);
        Stereo in(4 * kSecond);
        in.left = in.right = pinkNoise(in.size(), 0.08f, 2);
        const Stereo out = play(surround, in);
        for (size_t i = kSecond; i < out.size(); i++) {
            ASSERT_NEAR(out.left[i], out.right[i], 1e-4);
        }
    }
}

// At the target loudness and with a typical spectrum, there is little to
// change: the output follows the input
TEST(SurroundSoundTest, ReconstructsTheInput) {
    SurroundSound surround = make(Mode::kMusic, Output::kPlain);
    Stereo in(6 * kSecond);
    in.left = pinkNoise(in.size(), 0.05f, 3);
    const std::vector<float> other = pinkNoise(in.size(), 0.02f, 4);
    for (size_t i = 0; i < in.size(); i++) in.right[i] = 0.8f * in.left[i] + other[i];
    const Stereo out = play(surround, in);
    // The gain it settled at, then what is left without it
    const size_t from = 5 * kSecond;
    const size_t to = out.size();
    double xy = 0, xx = 0, yy = 0;
    for (size_t i = from; i < to; i++) {
        xy += static_cast<double>(in.left[i]) * out.left[i];
        xx += static_cast<double>(in.left[i]) * in.left[i];
        yy += static_cast<double>(out.left[i]) * out.left[i];
    }
    EXPECT_GT(xy / std::sqrt(xx * yy), 0.97);
}

// A sound on the left only, at the ears: with the processing, the far ear
// hears less of it, and later, than from the speakers as they are
TEST(SurroundSoundTest, SpeakersReachFurtherThanTheyAre) {
    // The speakers, 14 degrees off, on their way round a head of 8.75 cm:
    // Woodworth's delay at the far ear, and a loss there that is small at
    // these frequencies (measured heads': 1 to 3 dB)
    constexpr double kAngle = 14 * std::numbers::pi / 180;
    const double kDelay = 0.0875 / 343 * (kAngle + std::sin(kAngle));
    for (const auto& [hz, farDb] : {std::pair{500.f, -1.0}, {700.f, -1.3}, {900.f, -1.7}}) {
        const double kFar = std::pow(10, farDb / 20);
        SurroundSound surround = make(Mode::kMovie, Output::kSpeakersWide, Content::kMovie);
        Stereo in(3 * kSecond);
        for (size_t i = 0; i < in.size(); i++) {
            in.left[i] = 0.1f * static_cast<float>(std::sin(2 * std::numbers::pi * hz *
                                                            static_cast<double>(i) / kRate));
        }
        const Stereo out = play(surround, in);
        const std::complex<double> l = tone(out.left, hz, 2 * kSecond, 2 * kSecond + 9600);
        const std::complex<double> r = tone(out.right, hz, 2 * kSecond, 2 * kSecond + 9600);
        const std::complex<double> path = std::polar(kFar, -2 * std::numbers::pi * hz * kDelay);
        const std::complex<double> nearEar = l + r * path;
        const std::complex<double> farEar = r + l * path;
        const double lag = -std::arg(farEar / nearEar) / (2 * std::numbers::pi * hz);
        EXPECT_LT(std::abs(farEar), std::abs(nearEar)) << hz;
        EXPECT_GT(lag, 1.4 * kDelay) << hz;
    }
}

// A sound on one side stays on that side, at every frequency
TEST(SurroundSoundTest, SidesKeepTheirSide) {
    for (Output output : {Output::kHeadphones, Output::kSpeakersWide, Output::kSpeakersNarrow}) {
        for (float hz : {100.f, 300.f, 600.f, 1200.f, 1700.f, 2200.f, 3500.f, 6000.f, 12000.f}) {
            SurroundSound surround = make(Mode::kMovie, output, Content::kMovie);
            Stereo in(2 * kSecond);
            for (size_t i = 0; i < in.size(); i++) {
                in.left[i] = 0.1f * static_cast<float>(std::sin(2 * std::numbers::pi * hz *
                                                                static_cast<double>(i) / kRate));
            }
            const Stereo out = play(surround, in);
            const float left = db(std::abs(tone(out.left, hz, kSecond, kSecond + 9600)) / 0.1);
            const float right = db(std::abs(tone(out.right, hz, kSecond, kSecond + 9600)) / 0.1);
            EXPECT_GT(left, right + 3) << hz;
            EXPECT_NEAR(left, surround.levelGainDb(), 6.5f) << hz;
        }
    }
}

// The ambience gets wider: the channels' difference grows, their sum doesn't
TEST(SurroundSoundTest, AmbienceGetsWider) {
    for (Output output : {Output::kHeadphones, Output::kSpeakersWide}) {
        SurroundSound surround = make(Mode::kMovie, output, Content::kMovie);
        Stereo in(6 * kSecond);
        const std::vector<float> middle = pinkNoise(in.size(), 0.08f, 5);
        const std::vector<float> a = pinkNoise(in.size(), 0.03f, 6);
        const std::vector<float> b = pinkNoise(in.size(), 0.03f, 7);
        for (size_t i = 0; i < in.size(); i++) {
            in.left[i] = middle[i] + a[i];
            in.right[i] = middle[i] + b[i];
        }
        const Stereo out = play(surround, in);
        ASSERT_LT(surround.speechScore(), 0.1f);
        const auto width = [](const Stereo& s) {
            std::vector<float> sum(s.size()), difference(s.size());
            for (size_t i = 0; i < s.size(); i++) {
                sum[i] = s.left[i] + s.right[i];
                difference[i] = s.left[i] - s.right[i];
            }
            return db(rms(difference, 3 * kSecond, s.size()) / rms(sum, 3 * kSecond, s.size()));
        };
        EXPECT_GT(width(out), width(in) + 2);
        EXPECT_LT(width(out), width(in) + 12);
    }
}

double correlation(const std::vector<float>& a, const std::vector<float>& b, size_t from) {
    double ab = 0, aa = 0, bb = 0;
    for (size_t i = from; i < a.size(); i++) {
        ab += static_cast<double>(a[i]) * b[i];
        aa += static_cast<double>(a[i]) * a[i];
        bb += static_cast<double>(b[i]) * b[i];
    }
    return ab / std::sqrt(aa * bb + 1e-20);
}

std::vector<float> sine(float hz, float amplitude, size_t count) {
    std::vector<float> x(count);
    for (size_t i = 0; i < count; i++) {
        const double t = static_cast<double>(i) / kRate;
        x[i] = amplitude * static_cast<float>(std::sin(2 * std::numbers::pi * hz * t));
    }
    return x;
}

// From stereo, a voice in the middle comes from all four corners alike
TEST(SurroundSoundTest, MiddleComesFromAllCorners) {
    for (Output output : {Output::kSpeakersWide, Output::kSpeakersNarrow}) {
        SurroundSound surround = make(Mode::kMovie, output, Content::kMovie);
        const std::vector<float> voice = pinkNoise(4 * kSecond, 0.08f, 20);
        const Channels out = play(surround, Channels{voice, voice});
        ASSERT_EQ(out.size(), kCornerCount);
        for (size_t c = 1; c < kCornerCount; c++) {
            for (size_t i = kSecond; i < out[c].size(); i++) {
                ASSERT_NEAR(out[c][i], out[0][i], 1e-4);
            }
        }
    }
}

// ... a side comes from both of its corners, a little louder from the top, but
// for the lows
TEST(SurroundSoundTest, SidesComeFromBothCorners) {
    for (const auto& [hz, low, high] :
         {std::tuple{80.f, -0.5f, 0.5f}, {900.f, 0.5f, 3.f}, {4000.f, 0.5f, 3.f}}) {
        SurroundSound surround = make(Mode::kMovie, Output::kSpeakersWide, Content::kMovie);
        const Channels out = play(
                surround, Channels{sine(hz, 0.1f, 3 * kSecond), std::vector<float>(3 * kSecond)});
        const auto level = [&, hz = hz](Corner corner) {
            return db(std::abs(tone(out[corner], hz, 2 * kSecond, 2 * kSecond + 9600)) / 0.1);
        };
        EXPECT_GT(level(kTopLeft) - level(kBottomLeft), low) << hz;
        EXPECT_LT(level(kTopLeft) - level(kBottomLeft), high) << hz;
        EXPECT_GT(level(kTopLeft), level(kTopRight) + 3) << hz;
    }
}

// ... and the ambience too, louder from the bottom, and unlike at the top: the
// four corners are four channels, not two pairs of the same
TEST(SurroundSoundTest, AmbienceIsDifferentAtEachCorner) {
    SurroundSound surround = make(Mode::kMovie, Output::kSpeakersWide, Content::kMovie);
    const Channels in = {pinkNoise(6 * kSecond, 0.05f, 21), pinkNoise(6 * kSecond, 0.05f, 22)};
    Channels out = play(surround, in);
    // Without the lows, which are the same at both
    for (std::vector<float>& channel : out) {
        float low = 0;
        for (float& x : channel) {
            low += (x - low) * 0.1f;
            x -= low;
        }
    }
    const size_t from = 3 * kSecond;
    const size_t to = out[0].size();
    const float louder = db(rms(out[kBottomLeft], from, to) / rms(out[kTopLeft], from, to));
    EXPECT_GT(louder, 1);
    EXPECT_LT(louder, 4);
    for (size_t a = 0; a < kCornerCount; a++) {
        for (size_t b = 0; b < a; b++) {
            EXPECT_LT(std::abs(correlation(out[a], out[b], from)), 0.5) << a << " and " << b;
        }
    }
}

// By how many seconds the second sound is later than the first, from a tone's
// phase
double lag(const std::vector<float>& first, const std::vector<float>& second, float hz,
           size_t from) {
    const std::complex<double> ratio =
            tone(first, hz, from, from + 9600) / tone(second, hz, from, from + 9600);
    return std::arg(ratio) / (2 * std::numbers::pi * hz);
}

// With a pitch: lying flat, the nearer bottom plays the middle quieter and
// later, by what its way to the listener is shorter; and facing them, both ends
// play alike, however far it is raised beyond that, also over a listener who
// lies. Both ends together are as loud in any position.
TEST(SurroundSoundTest, PitchKeepsTheMiddleInTheMiddle) {
    constexpr float kHz = 700;  // whose period is longer than any lag
    for (const auto& [output, quieterDb, laterMs] :
         {std::tuple{Output::kSpeakersWide, 2.1, 0.32}, {Output::kSpeakersNarrow, 3.3, 0.49}}) {
        for (float pitch : {-30.f, 0.f, 25.f, 50.f, 90.f, 130.f, 180.f, -170.f}) {
            SurroundSound surround = make(Mode::kMovie, output, Content::kMovie);
            surround.setPitch(pitch);
            surround.reset();
            const std::vector<float> voice = sine(kHz, 0.1f, 3 * kSecond);
            const Channels out = play(surround, Channels{voice, voice});
            const double top = std::abs(tone(out[kTopLeft], kHz, 2 * kSecond, 2 * kSecond + 9600));
            const double bottom =
                    std::abs(tone(out[kBottomLeft], kHz, 2 * kSecond, 2 * kSecond + 9600));
            const double later = lag(out[kTopLeft], out[kBottomLeft], kHz, 2 * kSecond) * 1000;
            const bool faces = pitch >= 50 || pitch < -90;
            if (faces) {
                EXPECT_NEAR(db(top / bottom), 0, 0.05) << pitch;
                EXPECT_NEAR(later, 0, 0.005) << pitch;
            } else if (pitch <= 0) {
                EXPECT_NEAR(db(top / bottom), quieterDb, 0.1) << pitch;
                EXPECT_NEAR(later, laterMs, 0.01) << pitch;
            } else {
                EXPECT_GT(db(top / bottom), 0.5) << pitch;
                EXPECT_LT(db(top / bottom), quieterDb - 0.5) << pitch;
                EXPECT_GT(later, 0.05) << pitch;
                EXPECT_LT(later, laterMs - 0.05) << pitch;
            }

            SurroundSound without = make(Mode::kMovie, output, Content::kMovie);
            const Channels same = play(without, Channels{voice, voice});
            const double each =
                    std::abs(tone(same[kTopLeft], kHz, 2 * kSecond, 2 * kSecond + 9600));
            EXPECT_NEAR(db(std::hypot(top, bottom) / each), db(std::sqrt(2)), 0.1) << pitch;
        }
    }
}

// ... and the ambience, as loud as it arrives, goes from the bottom to the top as
// the tablet is raised
TEST(SurroundSoundTest, PitchMovesTheAmbience) {
    const Channels in = {pinkNoise(6 * kSecond, 0.05f, 40), pinkNoise(6 * kSecond, 0.05f, 41)};
    const auto topOverBottomDb = [&](float pitch) {
        SurroundSound surround = make(Mode::kMovie, Output::kSpeakersWide, Content::kMovie);
        surround.setPitch(pitch);
        surround.reset();
        const Channels out = play(surround, in);
        return db(rms(out[kTopLeft], 3 * kSecond, out[kTopLeft].size()) /
                  rms(out[kBottomLeft], 3 * kSecond, out[kBottomLeft].size()));
    };
    constexpr float kNearerBottomDb = 2.1f;
    EXPECT_LT(topOverBottomDb(0) - kNearerBottomDb, -1);
    EXPECT_GT(topOverBottomDb(90), 1);
}

// Without one again after some, it plays as if there never was one, but for
// rounding; and so do outputs other than the tablet's speakers
TEST(SurroundSoundTest, NothingOfThePitchStays) {
    const std::vector<float> shared = pinkNoise(12 * kSecond, 0.05f, 42);
    Channels in = {pinkNoise(12 * kSecond, 0.03f, 43), pinkNoise(12 * kSecond, 0.03f, 44)};
    for (std::vector<float>& channel : in) {
        for (size_t i = 0; i < channel.size(); i++) channel[i] += shared[i];
    }
    for (Output output : {Output::kHeadphones, Output::kSpeakersWide, Output::kSpeakersNarrow}) {
        SurroundSound never = make(Mode::kMovie, output);
        SurroundSound once = make(Mode::kMovie, output);
        const size_t half = in[0].size() / 2;
        std::vector<float> from(2 * half);
        const size_t channels = never.outputChannels();
        std::vector<float> expected(channels * half), actual(channels * half);
        for (size_t part = 0; part < 2; part++) {
            once.setPitch(part == 0 ? std::optional(20.0f) : std::nullopt);
            for (size_t i = 0; i < half; i++) {
                for (size_t c = 0; c < 2; c++) from[2 * i + c] = in[c][part * half + i];
            }
            never.process(from.data(), expected.data(), half);
            once.process(from.data(), actual.data(), half);
        }
        // The last second: the limiter and the glide have settled
        const size_t settled = channels * (half - kSecond);
        for (size_t i = settled; i < expected.size(); i++) {
            ASSERT_NEAR(actual[i], expected[i], 1e-5) << static_cast<int>(output);
        }
    }
}

// Moving the tablet doesn't click: a tone stays one
TEST(SurroundSoundTest, FollowsThePitchWithoutClicks) {
    SurroundSound surround = make(Mode::kMusic, Output::kSpeakersNarrow);
    const std::vector<float> steady = sine(440, 0.2f, 4 * kSecond);
    std::vector<float> in(2 * steady.size()), out(kCornerCount * steady.size());
    for (size_t i = 0; i < steady.size(); i++) in[2 * i] = in[2 * i + 1] = steady[i];
    constexpr size_t kPiece = 960;
    for (size_t i = 0; i < steady.size(); i += kPiece) {
        // Back and forth, all the way at once, twice a second
        surround.setPitch(i / (kSecond / 2) % 2 == 0 ? 0.0f : 90.0f);
        surround.process(&in[2 * i], &out[kCornerCount * i], kPiece);
    }
    // What a tone's samples are off from those before them, by its recurrence
    const float turn = 2 * std::cos(2 * std::numbers::pi_v<float> * 440 / kRate);
    for (size_t i = 2 * kSecond; i < steady.size(); i++) {
        const float* x = &out[kCornerCount * i + kBottomLeft];
        ASSERT_NEAR(x[0], turn * x[-4] - x[-8], 2e-3) << i;
    }
}

// About as loud as the stereo it comes from, at the same leveling
TEST(SurroundSoundTest, CornersKeepTheLoudness) {
    const std::vector<float> shared = pinkNoise(6 * kSecond, 0.05f, 23);
    Channels in = {pinkNoise(6 * kSecond, 0.03f, 24), pinkNoise(6 * kSecond, 0.03f, 25)};
    for (std::vector<float>& channel : in) {
        for (size_t i = 0; i < channel.size(); i++) channel[i] += shared[i];
    }
    SurroundSound surround = make(Mode::kMusic, Output::kSpeakersWide);
    const Channels out = play(surround, in);
    const auto power = [](const Channels& channels) {
        double sum = 0;
        for (const std::vector<float>& channel : channels) {
            sum += std::pow(rms(channel, 4 * kSecond, channel.size()), 2);
        }
        return sum / static_cast<double>(channels.size());
    };
    EXPECT_NEAR(10 * std::log10(power(out) / power(in)), surround.levelGainDb(), 2);
}

// All four speakers play, whatever the mode: none is much quieter than another
TEST(SurroundSoundTest, AllCornersPlay) {
    const std::vector<float> shared = pinkNoise(6 * kSecond, 0.05f, 27);
    Channels in = {pinkNoise(6 * kSecond, 0.03f, 28), pinkNoise(6 * kSecond, 0.03f, 29)};
    for (std::vector<float>& channel : in) {
        for (size_t i = 0; i < channel.size(); i++) channel[i] += shared[i];
    }
    for (Mode mode : {Mode::kMovie, Mode::kMusic, Mode::kVoice, Mode::kAuto}) {
        for (Output output : {Output::kSpeakersWide, Output::kSpeakersNarrow}) {
            SurroundSound surround = make(mode, output);
            const Channels out = play(surround, in);
            ASSERT_EQ(out.size(), kCornerCount);
            const float first = rms(out[0], 3 * kSecond, out[0].size());
            for (const std::vector<float>& corner : out) {
                EXPECT_NEAR(db(rms(corner, 3 * kSecond, corner.size()) / first), 0, 3);
            }
        }
    }
}

// A bed: its centre is the same at all corners; its front and its surround play
// at both ends of their side, louder at their own, and as loud in all as they
// are; and their lows are the same at both ends
TEST(SurroundSoundTest, BedPlaysFromAllCorners) {
    constexpr size_t kCount = 3 * kSecond;
    for (Mode mode : {Mode::kMovie, Mode::kMusic}) {
        for (float hz : {80.f, 1000.f, 2500.f}) {
            for (size_t channel = 0; channel < kBedChannelCount; channel++) {
                SCOPED_TRACE(testing::Message() << "channel " << channel << " at " << hz << " Hz");
                SurroundSound surround =
                        make(mode, Output::kSpeakersWide, Content::kMovie, 1, kBedChannelCount);
                Channels in(kBedChannelCount, std::vector<float>(kCount));
                in[channel] = sine(hz, 0.1f, kCount);
                const Channels out = play(surround, in);
                ASSERT_EQ(out.size(), kCornerCount);
                std::array<float, kCornerCount> levels;
                float power = 0;
                for (size_t c = 0; c < kCornerCount; c++) {
                    levels[c] =
                            db(std::abs(tone(out[c], hz, 2 * kSecond, 2 * kSecond + 9600)) / 0.1) -
                            surround.levelGainDb();
                    power += std::pow(10.f, levels[c] / 10);
                }
                if (channel == kBedCentre) {
                    for (float level : levels) EXPECT_NEAR(level, levels[0], 0.1f);
                    EXPECT_NEAR(10 * std::log10(power), 3, 4);  // and what a voice gets
                    continue;
                }
                const bool left = channel == kBedLeft || channel == kBedSurroundLeft;
                const float top = levels[left ? kTopLeft : kTopRight];
                const float bottom = levels[left ? kBottomLeft : kBottomRight];
                const float own =
                        channel == kBedLeft || channel == kBedRight ? top - bottom : bottom - top;
                if (hz < 200) {
                    EXPECT_NEAR(own, 0, 0.5);
                    continue;
                }
                EXPECT_GT(own, 3);
                EXPECT_LT(own, 7);
                EXPECT_NEAR(10 * std::log10(power), 0, 4);
                EXPECT_GT(top, levels[left ? kTopRight : kTopLeft] + 3);
                EXPECT_GT(bottom, levels[left ? kBottomRight : kBottomLeft] + 3);
            }
        }
    }
}

// A film's bed is about as loud as it is without this, at the same leveling
TEST(SurroundSoundTest, BedKeepsTheLoudness) {
    constexpr size_t kCount = 6 * kSecond;
    Channels in;
    for (uint32_t seed = 31; seed < 31 + kBedChannelCount; seed++) {
        in.push_back(pinkNoise(kCount, seed < 31 + kBedSurroundLeft ? 0.05f : 0.02f, seed));
    }
    std::vector<float> bed;
    for (size_t i = 0; i < kCount; i++) {
        for (const std::vector<float>& channel : in) bed.push_back(channel[i]);
    }
    std::vector<float> corners(kCount * kCornerCount);
    ChannelBed(0x3f, kRate).toCorners(bed.data(), corners.data(), kCount);
    // Of all corners together
    const float before = rms(corners, corners.size() / 2, corners.size());

    for (Mode mode : {Mode::kMovie, Mode::kMusic}) {
        SurroundSound surround =
                make(mode, Output::kSpeakersWide, Content::kMovie, 1, kBedChannelCount);
        const Channels out = play(surround, in);
        float power = 0;
        for (const std::vector<float>& corner : out) {
            const float level = rms(corner, 3 * kSecond, corner.size());
            power += level * level / kCornerCount;
        }
        EXPECT_NEAR(db(std::sqrt(power) / before), surround.levelGainDb(), 2);
    }
}

// Voices are found in a bed's centre as well
TEST(SurroundSoundTest, HearsSpeechInTheCentre) {
    SurroundSound surround =
            make(Mode::kMovie, Output::kSpeakersWide, Content::kMovie, 1, kBedChannelCount);
    Channels in(kBedChannelCount, std::vector<float>(10 * kSecond));
    const std::vector<float> noise = pinkNoise(10 * kSecond, 0.1f, 26);
    for (size_t i = 0; i < noise.size(); i++) {
        const double t = static_cast<double>(i) / kRate;
        const double wave = std::sin(2 * std::numbers::pi * 2 * t);
        const double syllable = std::sqrt(std::max(wave, 0.0));
        in[kBedCentre][i] = noise[i] * static_cast<float>(syllable + 0.03);
    }
    play(surround, in);
    EXPECT_GT(surround.speechScore(), 0.9f);
}

// Quiet and loud sounds come closer together, and one at the target stays
TEST(SurroundSoundTest, LoudnessGoesTowardsTheTarget) {
    const auto gainFor = [](float amplitude) {
        SurroundSound surround = make(Mode::kMovie, Output::kPlain, Content::kMovie);
        Stereo in(20 * kSecond);
        in.left = in.right = pinkNoise(in.size(), amplitude, 8);
        play(surround, in);
        return surround.levelGainDb();
    };
    const float quiet = gainFor(0.01f);
    const float middling = gainFor(0.11f);
    const float loud = gainFor(0.25f);
    EXPECT_GT(quiet, 6);
    EXPECT_LE(quiet, 9.01f);
    EXPECT_NEAR(middling, 0, 2);
    EXPECT_LT(loud, -2);
    EXPECT_GE(loud, -6.01f);
}

// The volume that is in the sound isn't undone
TEST(SurroundSoundTest, VolumeStaysTheUsers) {
    SurroundSound full = make(Mode::kMovie, Output::kHeadphones, Content::kMovie, 1);
    SurroundSound turnedDown = make(Mode::kMovie, Output::kHeadphones, Content::kMovie, 0.1f);
    Stereo loud(8 * kSecond);
    loud.left = loud.right = pinkNoise(loud.size(), 0.1f, 9);
    Stereo quiet = loud;
    for (float& x : quiet.left) x *= 0.1f;
    quiet.right = quiet.left;
    const Stereo a = play(full, loud);
    const Stereo b = play(turnedDown, quiet);
    EXPECT_NEAR(db(rms(a.left, 6 * kSecond, a.size()) / rms(b.left, 6 * kSecond, b.size())), 20,
                0.5);
}

// Silence isn't lifted, nor what comes after it
TEST(SurroundSoundTest, SilenceStaysSilent) {
    SurroundSound surround = make(Mode::kVoice, Output::kHeadphones);
    Stereo in(12 * kSecond);
    const std::vector<float> noise = pinkNoise(in.size(), 0.00005f, 10);
    const std::vector<float> sound = pinkNoise(in.size(), 0.1f, 11);
    for (size_t i = 0; i < in.size(); i++) {
        in.left[i] = in.right[i] = noise[i] + (i < 4 * kSecond ? sound[i] : 0);
    }
    const Stereo out = play(surround, in);
    EXPECT_LT(rms(out.left, 10 * kSecond, out.size()), 0.0003f);
}

TEST(SurroundSoundTest, NeverClips) {
    for (const auto& [mode, output] : {std::pair{Mode::kMovie, Output::kHeadphones},
                                       {Mode::kMusic, Output::kHeadphones},
                                       {Mode::kVoice, Output::kHeadphones},
                                       {Mode::kAuto, Output::kHeadphones},
                                       {Mode::kMovie, Output::kSpeakersWide},
                                       {Mode::kMusic, Output::kSpeakersNarrow}}) {
        SurroundSound surround = make(mode, output);
        Stereo in(4 * kSecond);
        const std::vector<float> a = pinkNoise(in.size(), 0.02f, 12);
        const std::vector<float> b = pinkNoise(in.size(), 0.02f, 13);
        for (size_t i = 0; i < in.size(); i++) {
            // Quiet, so that it is lifted; then at full scale from one sample
            // to the next, on opposite sides
            const bool burst = i > 3 * kSecond && i < 3 * kSecond + 9600;
            const float tone = static_cast<float>(
                    std::sin(2 * std::numbers::pi * 700 * static_cast<double>(i) / kRate));
            in.left[i] = burst ? tone : a[i];
            in.right[i] = burst ? -tone : b[i];
        }
        float peak = 0;
        for (const std::vector<float>& channel : play(surround, Channels{in.left, in.right})) {
            for (float x : channel) peak = std::max(peak, std::abs(x));
        }
        EXPECT_LE(peak, 0.981f);
        EXPECT_GT(peak, 0.5f);
    }
}

// Speech has gaps between its syllables, in the middle; music goes on
TEST(SurroundSoundTest, TellsSpeechFromMusic) {
    const auto scoreOf = [](const std::function<float(double)>& envelope, bool centred) {
        SurroundSound surround = make(Mode::kAuto, Output::kHeadphones);
        Stereo in(10 * kSecond);
        const std::vector<float> a = pinkNoise(in.size(), 0.1f, 14);
        const std::vector<float> b = pinkNoise(in.size(), 0.1f, 15);
        for (size_t i = 0; i < in.size(); i++) {
            const float e = envelope(static_cast<double>(i) / kRate);
            in.left[i] = e * a[i];
            in.right[i] = e * (centred ? a[i] : b[i]);
        }
        play(surround, in);
        return surround.speechScore();
    };
    const auto syllables = [](double t) {
        return static_cast<float>(
                       std::pow(std::max(std::sin(2 * std::numbers::pi * 2 * t), 0.0), 0.5)) +
               0.03f;
    };
    const auto steady = [](double t) {
        return static_cast<float>(0.8 + 0.2 * std::sin(2 * std::numbers::pi * 2 * t));
    };
    EXPECT_GT(scoreOf(syllables, true), 0.9f);
    EXPECT_LT(scoreOf(steady, true), 0.1f);
    EXPECT_LT(scoreOf(steady, false), 0.1f);
}

// Turned on and off while it plays: no click, and off is the input again
TEST(SurroundSoundTest, SwitchesWithoutClicks) {
    SurroundSound surround(kRate);
    surround.setMode(Mode::kMovie);
    std::vector<float> frames(2 * 480);
    float last = 0;
    float largestStep = 0;
    size_t position = 0;
    std::vector<float> input;
    for (int block = 0; block < 300; block++) {
        if (block == 100) surround.setEnabled(true);
        if (block == 200) surround.setEnabled(false);
        for (size_t i = 0; i < 480; i++, position++) {
            const double t = static_cast<double>(position) / kRate;
            frames[2 * i] = frames[2 * i + 1] =
                    static_cast<float>(0.25 * std::sin(2 * std::numbers::pi * 200 * t));
        }
        input = frames;
        surround.process(frames.data(), frames.data(), 480);
        for (size_t i = 0; i < 480; i++) {
            largestStep = std::max(largestStep, std::abs(frames[2 * i] - last));
            last = frames[2 * i];
        }
    }
    EXPECT_EQ(frames, input);
    EXPECT_EQ(surround.latencyFrames(), 0u);
    // The sine's own steps are 0.0065; the volume may rise by some decibels
    EXPECT_LT(largestStep, 0.022f);
}

// The pieces it gets don't matter
TEST(SurroundSoundTest, TurnsOnWithoutAGap) {
    // A whole number of periods in the delay, so that both sounds are in step
    // while one fades to the other
    constexpr float kHz = kRate / 256;
    for (Output output : {Output::kSpeakersWide, Output::kHeadphones}) {
        SurroundSound surround = make(Mode::kMusic, output, Content::kMusic);
        surround.setEnabled(false);
        surround.reset();
        const std::vector<float> tone = sine(kHz, 0.1f, 2 * kSecond);
        const size_t channels = surround.outputChannels();
        std::vector<float> in(2 * tone.size()), out(channels * tone.size());
        for (size_t i = 0; i < tone.size(); i++) {
            in[2 * i] = in[2 * i + 1] = tone[i];
            for (size_t c = 0; c < channels; c++) out[channels * i + c] = tone[i];
        }
        surround.process(in.data(), out.data(), kSecond);
        surround.setEnabled(true);
        surround.process(&in[2 * kSecond], &out[channels * kSecond], kSecond);
        // The level of each period, from before to well after
        std::vector<float> first(tone.size());
        for (size_t i = 0; i < first.size(); i++) first[i] = out[channels * i];
        const float before = rms(first, kSecond - 2560, kSecond);
        for (size_t i = kSecond - 512; i + 256 <= kSecond + kSecond / 5; i += 64) {
            EXPECT_NEAR(db(rms(first, i, i + 256) / before), 0, 2) << i - kSecond;
        }
    }
}

TEST(SurroundSoundTest, AnyPieceSize) {
    Stereo in(kSecond);
    in.left = pinkNoise(in.size(), 0.1f, 16);
    in.right = pinkNoise(in.size(), 0.1f, 17);
    SurroundSound a = make(Mode::kMovie, Output::kHeadphones);
    SurroundSound b = make(Mode::kMovie, Output::kHeadphones);
    const Stereo x = play(a, in, 960);
    const Stereo y = play(b, in, 37);
    EXPECT_EQ(x.left, y.left);
    EXPECT_EQ(x.right, y.right);
}

// A2DP's rates: the same sound, whatever the rate
TEST(SurroundSoundTest, OtherRates) {
    for (float rate : {44100.f, 88200.f, 96000.f}) {
        SurroundSound surround(rate);
        surround.setMode(Mode::kMusic);
        surround.setEnabled(true);
        surround.reset();
        const size_t count = static_cast<size_t>(4 * rate);
        Stereo in(count);
        for (size_t i = 0; i < count; i++) {
            in.left[i] = in.right[i] =
                    0.1f * static_cast<float>(std::sin(2 * std::numbers::pi * 1000 *
                                                       static_cast<double>(i) / rate));
        }
        const Stereo out = play(surround, in);
        const float gain =
                db(rms(out.left, count / 2, out.size()) / rms(in.left, count / 2, out.size()));
        EXPECT_NEAR(gain, surround.levelGainDb(), 3.1f) << rate;
        EXPECT_LE(static_cast<float>(surround.latencyFrames()) / rate, 0.018f);
    }
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
