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

#include <optional>

#include "EchoCanceller.h"
#include "SoundCard.h"
#include "core-impl/Stream.h"

struct pcm;

namespace aidl::android::hardware::audio::core::gts6lwifi {

// An external display's speakers, over DisplayPort: Android's stereo, as it
// is, through the ADSP to the DisplayPort controller
class StreamOutDisplayPort final : public StreamOut, public StreamCommonImpl {
  public:
    friend class ndk::SharedRefBase;

    StreamOutDisplayPort(
            StreamContext&& context,
            const ::aidl::android::hardware::audio::common::SourceMetadata& sourceMetadata,
            const std::optional<::aidl::android::media::audio::common::AudioOffloadInfo>&
                    offloadInfo,
            std::shared_ptr<EchoReference> echo);
    ~StreamOutDisplayPort();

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
    void onClose(StreamDescriptor::State) override { defaultOnClose(); }
    void openPcm();
    void closePcm();
    void tellEchoCanceller(const int16_t* frames, size_t frameCount);

    const int mSampleRate;

    // Used on the worker thread only
    struct pcm* mPcm = nullptr;
    bool mStarted = false;  // without a PCM: play nothing, in real time
    PcmRetry mRetry;
    EchoReference::Player mEcho;
    std::vector<float> mEchoFrames;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
