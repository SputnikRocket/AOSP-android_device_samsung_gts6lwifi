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

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include <android-base/thread_annotations.h>
#include <modules/audio_processing/include/audio_processing.h>

namespace aidl::android::hardware::audio::core::gts6lwifi {

// What the tablet plays, for the echo canceller of a recording: the sum of
// all outputs, in stereo, on the recording's own time line, which counts its
// frames. The same clock of the sound card drives the microphones and the
// speakers, so an output only has to be lined up once, as it starts.
class EchoReference {
  public:
    static constexpr size_t kChannels = 2;
    static constexpr int kSampleRate = 48000;

    // One output's share, used on its worker thread
    class Player {
      public:
        explicit Player(std::shared_ptr<EchoReference> reference)
            : mReference(std::move(reference)) {}

        // Whether a recording needs the output's sound at the moment
        bool isNeeded() const { return mReference->isRunning(); }
        // Interleaved stereo frames, of which the first is heard at playedNs
        // (CLOCK_MONOTONIC)
        void write(const float* frames, size_t frameCount, int64_t playedNs);

      private:
        const std::shared_ptr<EchoReference> mReference;
        int64_t mNext = 0;  // where the next frames go on
        uint64_t mRecording = 0;
    };

    // For the recording: from its first frame, 0, on
    void start();
    void stop();
    bool isRunning() const;
    // Its frame `frame` was recorded at timeNs
    void setTime(int64_t frame, int64_t timeNs);
    // What was played as its frames from `frame` on were recorded
    void read(int64_t frame, float* out, size_t frameCount) const;

  private:
    // Outputs are taken for this much earlier than they say: the canceller
    // finds the echo's delay by itself, but only an echo after its sound
    static constexpr int64_t kLeadFrames = 480;
    // An output that is further off its place than this, after a gap in what
    // it plays, is lined up again: more than the sound card's time stamps vary
    static constexpr int64_t kMaxSkewFrames = 960;
    static constexpr int64_t kRingFrames = kSampleRate;  // 1 s

    void add(int64_t start, const float* frames, int64_t frameCount) REQUIRES(mLock);

    mutable std::mutex mLock;
    uint64_t mRecording GUARDED_BY(mLock) = 0;  // counts them
    bool mRunning GUARDED_BY(mLock) = false;
    bool mHasTime GUARDED_BY(mLock) = false;
    double mTimeZero GUARDED_BY(mLock) = 0;  // of frame 0, in frames
    int64_t mEnd GUARDED_BY(mLock) = 0;      // of what was written, in frames
    std::vector<float> mRing GUARDED_BY(mLock);
};

// Takes the sound of the tablet's speakers out of a recording, for calls:
// WebRTC's echo canceller (AEC3), as AOSP has it. AudioFlinger doesn't tell
// Android's own effect, which has the same one, what is played.
class EchoCanceller {
  public:
    EchoCanceller(std::shared_ptr<EchoReference> reference, size_t channels);
    ~EchoCanceller();

    // Interleaved frames at 48 kHz, in place, of which the last was recorded at
    // recordedNs, if that is known. A count that isn't a multiple of
    // 10 ms delays the recording by up to 10 ms, once.
    void process(int16_t* frames, size_t frameCount, std::optional<int64_t> recordedNs);

  private:
    static constexpr size_t kBlockFrames = EchoReference::kSampleRate / 100;

    void processBlock(int16_t* block);

    const std::shared_ptr<EchoReference> mReference;
    const size_t mChannels;
    const rtc::scoped_refptr<webrtc::AudioProcessing> mProcessing;
    int64_t mFrames = 0;  // that came in
    int64_t mCancelled = 0;
    std::vector<int16_t> mIn;   // less than a block
    std::vector<int16_t> mOut;  // not given back yet
    std::vector<float> mPlayed;
    std::vector<float> mPlayedLeft;
    std::vector<float> mPlayedRight;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
