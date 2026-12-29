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

#include <memory>

#include "EchoCanceller.h"
#include "GravitySensor.h"
#include "HotwordDsp.h"
#include "MicInput.h"
#include "SoundCard.h"
#include "SpeakerAmps.h"
#include "StreamOutDisplayPort.h"
#include "StreamOutSpeakers.h"
#include "core-impl/Module.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

// The primary ("default") module: the speakers, an external display's over
// DisplayPort, and the microphones. AOSP's default HAL serves the other
// modules.
class PrimaryModule final : public Module {
  public:
    PrimaryModule(std::unique_ptr<Configuration>&& config, std::shared_ptr<MicInput> micInput,
                  std::shared_ptr<HotwordDsp> hotwordDsp);

    ndk::ScopedAStatus updateScreenRotation(ScreenRotation rotation) override;

  protected:
    ndk::ScopedAStatus populateConnectedDevicePort(
            ::aidl::android::media::audio::common::AudioPort* audioPort,
            int32_t nextPortId) override;
    ndk::ScopedAStatus createInputStream(
            StreamContext&& context,
            const ::aidl::android::hardware::audio::common::SinkMetadata& sinkMetadata,
            const std::vector<::aidl::android::media::audio::common::MicrophoneInfo>& microphones,
            std::shared_ptr<StreamIn>* result) override;
    ndk::ScopedAStatus createOutputStream(
            StreamContext&& context,
            const ::aidl::android::hardware::audio::common::SourceMetadata& sourceMetadata,
            const std::optional<::aidl::android::media::audio::common::AudioOffloadInfo>&
                    offloadInfo,
            std::shared_ptr<StreamOut>* result) override;
    int32_t getNominalLatencyMs(
            const ::aidl::android::media::audio::common::AudioPortConfig& portConfig) override;
    ndk::ScopedAStatus calculateBufferSizeFrames(
            const ::aidl::android::media::audio::common::AudioFormatDescription& format,
            const ::aidl::android::media::audio::common::AudioIoFlags& flags, int32_t latencyMs,
            int32_t sampleRateHz, int32_t* bufferSizeFrames) override;

  private:
    const std::shared_ptr<RotationState> mRotation;
    const std::shared_ptr<SpeakerAmps> mAmps;
    const std::shared_ptr<MicInput> mMicInput;
    const std::shared_ptr<HotwordDsp> mHotwordDsp;
    const std::shared_ptr<DisplayPortOwner> mDisplayPort;
    const std::shared_ptr<SharedPcm> mSharedPcm;
    const std::shared_ptr<EchoReference> mEcho;  // what the outputs play, for the microphones
    const std::shared_ptr<GravitySensor> mGravity;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
