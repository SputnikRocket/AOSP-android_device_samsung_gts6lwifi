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

#define LOG_TAG "AHAL_EchoCanceller"

#include "EchoCanceller.h"

#include <algorithm>
#include <cmath>

#include <android-base/logging.h>

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

double toFrames(int64_t timeNs) {
    return static_cast<double>(timeNs) * EchoReference::kSampleRate / 1e9;
}

rtc::scoped_refptr<webrtc::AudioProcessing> createProcessing(size_t channels) {
    webrtc::AudioProcessing::Config config;
    config.pipeline.maximum_internal_processing_rate = EchoReference::kSampleRate;
    config.pipeline.multi_channel_render = true;
    config.pipeline.multi_channel_capture = channels > 1;
    config.echo_canceller.enabled = true;
    return webrtc::AudioProcessingBuilder().SetConfig(config).Create();
}

}  // namespace

void EchoReference::Player::write(const float* frames, size_t frameCount, int64_t playedNs) {
    std::lock_guard<std::mutex> lock(mReference->mLock);
    if (!mReference->mRunning || !mReference->mHasTime) return;

    const auto start =
            std::llround(toFrames(playedNs) - mReference->mTimeZero) - EchoReference::kLeadFrames;
    if (mRecording != mReference->mRecording || std::abs(start - mNext) > kMaxSkewFrames) {
        mRecording = mReference->mRecording;
        mNext = start;
    }
    const auto count = static_cast<int64_t>(frameCount);
    mReference->add(mNext, frames, count);
    mNext += count;
}

void EchoReference::start() {
    std::lock_guard<std::mutex> lock(mLock);
    mRing.assign(kRingFrames * kChannels, 0.0f);
    mEnd = 0;
    mRecording++;
    mHasTime = false;
    mRunning = true;
}

void EchoReference::stop() {
    std::lock_guard<std::mutex> lock(mLock);
    mRunning = false;
    mRing = {};
}

bool EchoReference::isRunning() const {
    std::lock_guard<std::mutex> lock(mLock);
    return mRunning;
}

void EchoReference::setTime(int64_t frame, int64_t timeNs) {
    // Smoothed, as the sound card's time stamps vary; a larger step is a gap
    // in the recording
    constexpr double kSmoothing = 0.05;
    const double zero = toFrames(timeNs) - static_cast<double>(frame);
    std::lock_guard<std::mutex> lock(mLock);
    if (!mHasTime || std::abs(zero - mTimeZero) > static_cast<double>(kMaxSkewFrames)) {
        mTimeZero = zero;
        mHasTime = true;
    } else {
        mTimeZero += kSmoothing * (zero - mTimeZero);
    }
}

void EchoReference::add(int64_t start, const float* frames, int64_t frameCount) {
    // Frames before the recording, and more than the ring has, are left out
    const int64_t end = start + frameCount;
    const int64_t first = std::max({start, end - kRingFrames, mEnd - kRingFrames, int64_t{0}});
    if (first >= end) return;

    for (int64_t i = std::max(mEnd, end - kRingFrames); i < end; i++) {
        std::fill_n(mRing.begin() + (i % kRingFrames) * kChannels, kChannels, 0.0f);
    }
    mEnd = std::max(mEnd, end);
    for (int64_t i = first; i < end; i++) {
        for (size_t channel = 0; channel < kChannels; channel++) {
            mRing[static_cast<size_t>(i % kRingFrames) * kChannels + channel] +=
                    frames[static_cast<size_t>(i - start) * kChannels + channel];
        }
    }
}

void EchoReference::read(int64_t frame, float* out, size_t frameCount) const {
    std::lock_guard<std::mutex> lock(mLock);
    for (size_t i = 0; i < frameCount; i++, frame++, out += kChannels) {
        if (mRunning && frame < mEnd && frame >= std::max(mEnd - kRingFrames, int64_t{0})) {
            std::copy_n(mRing.begin() + (frame % kRingFrames) * kChannels, kChannels, out);
        } else {
            std::fill_n(out, kChannels, 0.0f);
        }
    }
}

EchoCanceller::EchoCanceller(std::shared_ptr<EchoReference> reference, size_t channels)
    : mReference(std::move(reference)),
      mChannels(channels),
      mProcessing(createProcessing(channels)),
      mPlayed(kBlockFrames * EchoReference::kChannels),
      mPlayedLeft(kBlockFrames),
      mPlayedRight(kBlockFrames) {
    if (mProcessing == nullptr) {
        LOG(ERROR) << "cannot create the echo canceller";
    }
    mReference->start();
}

EchoCanceller::~EchoCanceller() {
    mReference->stop();
}

void EchoCanceller::process(int16_t* frames, size_t frameCount, std::optional<int64_t> recordedNs) {
    if (mProcessing == nullptr) return;

    mFrames += static_cast<int64_t>(frameCount);
    if (recordedNs.has_value()) mReference->setTime(mFrames, *recordedNs);

    const size_t samples = frameCount * mChannels;
    const size_t blockSamples = kBlockFrames * mChannels;
    mIn.insert(mIn.end(), frames, frames + samples);
    size_t done = 0;
    for (; done + blockSamples <= mIn.size(); done += blockSamples) {
        processBlock(mIn.data() + done);
    }
    mOut.insert(mOut.end(), mIn.begin(), mIn.begin() + static_cast<ptrdiff_t>(done));
    mIn.erase(mIn.begin(), mIn.begin() + static_cast<ptrdiff_t>(done));

    // Silence in front of the first frames, for those that wait for their block
    if (mOut.size() < samples) mOut.insert(mOut.begin(), samples - mOut.size(), 0);
    std::copy_n(mOut.begin(), samples, frames);
    mOut.erase(mOut.begin(), mOut.begin() + static_cast<ptrdiff_t>(samples));
}

void EchoCanceller::processBlock(int16_t* block) {
    mReference->read(mCancelled, mPlayed.data(), kBlockFrames);
    mCancelled += kBlockFrames;
    for (size_t i = 0; i < kBlockFrames; i++) {
        mPlayedLeft[i] = mPlayed[i * EchoReference::kChannels];
        mPlayedRight[i] = mPlayed[i * EchoReference::kChannels + 1];
    }
    const float* const played[] = {mPlayedLeft.data(), mPlayedRight.data()};
    const webrtc::StreamConfig playedConfig(EchoReference::kSampleRate, EchoReference::kChannels);
    const webrtc::StreamConfig config(EchoReference::kSampleRate, mChannels);
    if (mProcessing->AnalyzeReverseStream(played, playedConfig) != 0 ||
        mProcessing->ProcessStream(block, config, config, block) != 0) {
        LOG(WARNING) << __func__ << ": the echo canceller failed";
    }
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
