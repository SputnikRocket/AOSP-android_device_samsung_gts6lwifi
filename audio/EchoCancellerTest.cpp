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

#include "EchoCanceller.h"

#include <cmath>
#include <random>
#include <vector>

#include <gtest/gtest.h>

namespace aidl::android::hardware::audio::core::gts6lwifi {
namespace {

constexpr size_t kRate = EchoReference::kSampleRate;
constexpr size_t kPeriod = 960;              // of the microphones
constexpr int64_t kStartNs = 5'000'000'000;  // on the monotonic clock

int64_t toNs(size_t frame) {
    return kStartNs + static_cast<int64_t>(frame) * 1'000'000'000 / static_cast<int64_t>(kRate);
}

// Noise with the ups and downs of speech, a few syllables a second, and a pause
// every other second
std::vector<float> speech(size_t frames, unsigned int seed, float syllableHz) {
    std::mt19937 random(seed);
    std::normal_distribution<float> noise(0, 0.15f);
    std::vector<float> out(frames);
    float low = 0;
    for (size_t i = 0; i < frames; i++) {
        low += 0.2f * (noise(random) - low);
        const float syllable = std::sin(3.14159265f * syllableHz * static_cast<float>(i) / kRate);
        const bool pause = i / kRate % 2 == 1;
        out[i] = pause ? 0 : 3 * low * syllable * syllable;
    }
    return out;
}

// The way from a speaker to a microphone: a delay, and a room's decay
std::vector<float> echoOf(const std::vector<float>& sound, size_t delay, unsigned int seed) {
    constexpr size_t kTaps = 30;
    constexpr size_t kTapDistance = 37;
    std::mt19937 random(seed);
    std::normal_distribution<float> gain(0, 0.3f);
    std::vector<float> out(sound.size());
    for (size_t tap = 0; tap < kTaps; tap++) {
        const float tapGain = gain(random) * std::exp(-0.15f * static_cast<float>(tap));
        for (size_t i = delay + tap * kTapDistance; i < out.size(); i++) {
            out[i] += tapGain * sound[i - delay - tap * kTapDistance];
        }
    }
    return out;
}

double levelDb(const std::vector<float>& sound, size_t from, size_t to) {
    double sum = 0;
    for (size_t i = from; i < to; i++) sum += static_cast<double>(sound[i]) * sound[i];
    return 10 * std::log10(sum / static_cast<double>(to - from) + 1e-12);
}

struct Call {
    std::vector<float> left;  // what the tablet plays
    std::vector<float> right;
    std::vector<float> echo;   // what the microphone gets of it
    std::vector<float> voice;  // and of the user
    size_t outputs = 1;        // that play it, a part each
    size_t period = kPeriod;

    // The recording with the echo cancelled
    std::vector<float> record() const {
        const auto reference = std::make_shared<EchoReference>();
        std::vector<EchoReference::Player> players(outputs, EchoReference::Player(reference));
        EchoCanceller canceller(reference, 1);
        std::vector<float> out;
        size_t played = 0;
        for (size_t frame = 0; frame + period <= voice.size(); frame += period) {
            // An output writes 20 ms ahead of what is heard
            for (; played < std::min(frame + period + kPeriod, left.size()); played += 480) {
                std::vector<float> stereo(480 * 2);
                for (size_t i = 0; i < 480 && played + i < left.size(); i++) {
                    stereo[i * 2] = left[played + i] / static_cast<float>(outputs);
                    stereo[i * 2 + 1] = right[played + i] / static_cast<float>(outputs);
                }
                // The time stamps vary by up to 5 ms
                const int64_t jitter = static_cast<int64_t>(played * 7919 % 5'000'000);
                for (auto& player : players) {
                    if (player.isNeeded()) player.write(stereo.data(), 480, toNs(played) + jitter);
                }
            }
            std::vector<int16_t> block(period);
            for (size_t i = 0; i < period; i++) {
                const float sample = (voice[frame + i] + echo[frame + i]) * 32767;
                block[i] = static_cast<int16_t>(std::clamp(sample, -32767.0f, 32767.0f));
            }
            canceller.process(block.data(), period, toNs(frame + period));
            for (const int16_t sample : block) out.push_back(static_cast<float>(sample) / 32768);
        }
        return out;
    }
};

Call farEndOnly(size_t seconds) {
    Call call;
    const size_t frames = seconds * kRate;
    call.left = speech(frames, 1, 3);
    call.right = speech(frames, 2, 2);
    call.echo = echoOf(call.left, 700, 3);
    const std::vector<float> right = echoOf(call.right, 500, 4);
    for (size_t i = 0; i < frames; i++) call.echo[i] += right[i];
    call.voice.assign(frames, 0);
    return call;
}

TEST(EchoCancellerTest, CancelsTheSpeakers) {
    const Call call = farEndOnly(10);
    const std::vector<float> out = call.record();
    const size_t from = 5 * kRate;
    EXPECT_LT(levelDb(out, from, out.size()), levelDb(call.echo, from, out.size()) - 20);
}

TEST(EchoCancellerTest, SumsTheOutputs) {
    Call call = farEndOnly(10);
    call.outputs = 3;
    const std::vector<float> out = call.record();
    const size_t from = 5 * kRate;
    EXPECT_LT(levelDb(out, from, out.size()), levelDb(call.echo, from, out.size()) - 20);
}

TEST(EchoCancellerTest, KeepsTheVoice) {
    Call call = farEndOnly(10);
    call.voice = speech(call.voice.size(), 5, 4);
    std::fill(call.left.begin(), call.left.end(), 0.0f);
    std::fill(call.right.begin(), call.right.end(), 0.0f);
    std::fill(call.echo.begin(), call.echo.end(), 0.0f);
    const std::vector<float> out = call.record();
    const size_t from = 5 * kRate;
    EXPECT_NEAR(levelDb(out, from, out.size()), levelDb(call.voice, from, out.size()), 1);
}

TEST(EchoCancellerTest, KeepsTheVoiceOverTheSpeakers) {
    Call call = farEndOnly(12);
    call.voice = speech(call.voice.size(), 5, 4);
    for (float& sample : call.voice) sample *= 2;
    // The canceller first has to learn the echo by itself, as it does while
    // the other side greets: with a voice over it from the start, it holds
    // both back
    std::fill_n(call.voice.begin(), 5 * kRate, 0.0f);
    const std::vector<float> out = call.record();
    const size_t from = 6 * kRate;
    EXPECT_GT(levelDb(out, from, out.size()), levelDb(call.voice, from, out.size()) - 6);
}

TEST(EchoCancellerTest, TakesAnyBlockSize) {
    Call call = farEndOnly(10);
    call.period = 700;
    const std::vector<float> out = call.record();
    const size_t from = 5 * kRate;
    EXPECT_LT(levelDb(out, from, out.size()), levelDb(call.echo, from, out.size()) - 20);
}

TEST(EchoReferenceTest, IsSilentWhereNothingPlayed) {
    const auto reference = std::make_shared<EchoReference>();
    EchoReference::Player player(reference);
    EXPECT_FALSE(player.isNeeded());
    reference->start();
    EXPECT_TRUE(player.isNeeded());
    reference->setTime(0, toNs(0));
    const std::vector<float> ones(480 * 2, 1.0f);
    player.write(ones.data(), 480, toNs(4800));
    player.write(ones.data(), 480, toNs(2 * kRate));  // after a pause
    std::vector<float> out(3 * kRate * 2);
    reference->read(0, out.data(), 3 * kRate);
    float sum = 0;
    for (const float sample : out) sum += sample;
    EXPECT_EQ(sum, 480 * 2);  // the first is older than the ring
    EXPECT_EQ(out[(2 * kRate - 480) * 2], 1);
    EXPECT_EQ(out[2 * kRate * 2], 0);
}

}  // namespace
}  // namespace aidl::android::hardware::audio::core::gts6lwifi
