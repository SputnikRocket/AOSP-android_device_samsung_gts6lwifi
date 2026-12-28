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

#include <vector>

#include "SoundCard.h"
#include "core-impl/StreamUsb.h"

struct pcm;

namespace aidl::android::hardware::audio::core::gts6lwifi {

// USB headphones, which the ADSP plays on through the USB controller. If it
// can't, or no longer, the stream goes on as AOSP's, which writes to the
// headphones' own PCM: both take the same frames.
class StreamOutUsb final : public StreamOut, public StreamUsb, public StreamOutHwVolumeHelper {
  public:
    friend class ndk::SharedRefBase;

    // Whether the user wants the ADSP to play (the switch in Settings), and
    // it can: 16-bit stereo at 48 kHz, its port's format (the kernel's sm8250.c)
    static bool isForDsp(
            const ::aidl::android::media::audio::common::AudioFormatDescription& format,
            const ::aidl::android::media::audio::common::AudioChannelLayout& layout,
            int sampleRate);

    static const ::aidl::android::media::audio::common::AudioChannelLayout kChannelLayout;

    StreamOutUsb(StreamContext&& context,
                 const ::aidl::android::hardware::audio::common::SourceMetadata& sourceMetadata);
    ~StreamOutUsb();

    // DriverInterface, on the stream's worker thread
    ::android::status_t drain(StreamDescriptor::DrainMode mode) override;
    ::android::status_t standby() override;
    ::android::status_t start() override;
    ::android::status_t transfer(void* buffer, size_t frameCount, size_t* actualFrameCount,
                                 int32_t* latencyMs) override;
    ::android::status_t refinePosition(StreamDescriptor::Position* position) override;
    void shutdown() override;

  private:
    void onClose(StreamDescriptor::State) override { defaultOnClose(); }
    ndk::ScopedAStatus getHwVolume(std::vector<float>* _aidl_return) override;
    ndk::ScopedAStatus setHwVolume(const std::vector<float>& in_channelVolumes) override;

    bool openDspPcm();
    void closeDspPcm();

    // The ADSP's stream, if it is the one that plays. Used on the worker
    // thread only.
    struct pcm* mDspPcm = nullptr;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
