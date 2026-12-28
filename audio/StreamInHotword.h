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
#include <vector>

#include "HotwordDsp.h"
#include "core-impl/Stream.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

// What the microphones' codec heard as it detected a hotword, the hotword
// included, and what follows: the app that listens reads it, to check the
// hotword and take the command after it.
class StreamInHotword final : public StreamIn, public StreamCommonImpl {
  public:
    friend class ndk::SharedRefBase;

    // AudioFlinger's reads: 20 ms
    static constexpr int32_t kBufferFrames = HotwordDsp::kSampleRate / 50;

    StreamInHotword(
            StreamContext&& context,
            const ::aidl::android::hardware::audio::common::SinkMetadata& sinkMetadata,
            const std::vector<::aidl::android::media::audio::common::MicrophoneInfo>& microphones,
            std::shared_ptr<HotwordDsp> dsp);
    ~StreamInHotword();

    // DriverInterface, on the stream's worker thread
    ::android::status_t init(DriverCallbackInterface* callback) override;
    ::android::status_t drain(StreamDescriptor::DrainMode mode) override;
    ::android::status_t flush() override;
    ::android::status_t pause() override;
    ::android::status_t standby() override;
    ::android::status_t start() override;
    ::android::status_t transfer(void* buffer, size_t frameCount, size_t* actualFrameCount,
                                 int32_t* latencyMs) override;
    void shutdown() override;

  private:
    void onClose(StreamDescriptor::State) override { defaultOnClose(); }

    const std::shared_ptr<HotwordDsp> mDsp;

    bool mReads = false;  // on the worker thread only
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
