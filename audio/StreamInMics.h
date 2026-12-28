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

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "EchoCanceller.h"
#include "MicInput.h"
#include "MicTuning.h"
#include "SoundCard.h"
#include "core-impl/Stream.h"

struct pcm;

namespace aidl::android::hardware::audio::core::gts6lwifi {

// The two microphones, on the CS48L33 codec, as one stream: the main
// microphone for mono, both (sub on the left, main on the right, as stock)
// for stereo. In high resolution, 24 bits and up to 96 kHz, it is another of the
// ADSP's streams, which records beside the usual one.
class StreamInMics final : public StreamIn, public StreamCommonImpl {
  public:
    friend class ndk::SharedRefBase;

    StreamInMics(
            StreamContext&& context,
            const ::aidl::android::hardware::audio::common::SinkMetadata& sinkMetadata,
            const std::vector<::aidl::android::media::audio::common::MicrophoneInfo>& microphones,
            std::shared_ptr<MicInput> input, std::shared_ptr<SharedPcm> sharedPcm,
            std::shared_ptr<EchoReference> echo);
    ~StreamInMics();

    // DriverInterface, on the stream's worker thread
    ::android::status_t init(DriverCallbackInterface* callback) override;
    ::android::status_t drain(StreamDescriptor::DrainMode mode) override;
    ::android::status_t flush() override;
    ::android::status_t pause() override;
    ::android::status_t standby() override;
    ::android::status_t start() override;
    ::android::status_t transfer(void* buffer, size_t frameCount, size_t* actualFrameCount,
                                 int32_t* latencyMs) override;
    ::android::status_t refinePosition(StreamDescriptor::Position* position) override;
    void shutdown() override;

  private:
    // Android's echo canceller effect is on: the HAL does its work
    ndk::ScopedAStatus addEffect(
            const std::shared_ptr<::aidl::android::hardware::audio::effect::IEffect>& in_effect)
            override;
    ndk::ScopedAStatus removeEffect(
            const std::shared_ptr<::aidl::android::hardware::audio::effect::IEffect>& in_effect)
            override;

    void onClose(StreamDescriptor::State) override { defaultOnClose(); }

    void openPcm();
    void closePcm();
    size_t tuningLatencyFrames() const;
    void cancelEcho(int16_t* frames, size_t frameCount);

    const int mSampleRate;
    const size_t mChannels;                                        // 1 or 2
    const ::aidl::android::media::audio::common::PcmType mFormat;  // to Android
    const bool mHighResolution;
    const unsigned int mPeriodFrames;
    const MicGains mGains;
    const bool mRecording;  // one that has the microphones' tuning

    const std::shared_ptr<MicInput> mInput;
    const std::shared_ptr<SharedPcm> mSharedPcm;  // in high resolution
    const std::shared_ptr<EchoReference> mEcho;
    std::atomic<bool> mCancelsEcho = false;

    // Used on the worker thread only
    struct pcm* mPcm = nullptr;
    bool mStarted = false;  // without a PCM: record silence, in real time
    PcmRetry mRetry;
    std::vector<int32_t> mFrames;             // from the sound card, of either size
    std::vector<float> mSamples;              // of both microphones
    std::vector<float> mRecorded;             // the stream's channels
    std::optional<MicTuner> mTuner;           // none if the stream isn't tuned
    std::optional<EchoCanceller> mCanceller;  // while the effect is on
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
