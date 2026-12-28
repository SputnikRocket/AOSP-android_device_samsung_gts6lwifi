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
#include <optional>

#include "core-impl/ModuleUsbBase.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

// AOSP's USB module (ModuleUsb), and with a switch in Settings, headphones that
// the ADSP plays on by itself (StreamOutUsb.h): Android wakes up 50 times a
// second for them, and the processor not at all for the USB controller. That
// is for 16-bit stereo at 48 kHz only, so that it is off at first: without it,
// headphones get the finest format they have.
class UsbModule final : public ModuleUsbBase {
  public:
    explicit UsbModule(std::unique_ptr<Configuration>&& config);

  private:
    ndk::ScopedAStatus createOutputStream(
            StreamContext&& context,
            const ::aidl::android::hardware::audio::common::SourceMetadata& sourceMetadata,
            const std::optional<::aidl::android::media::audio::common::AudioOffloadInfo>&
                    offloadInfo,
            std::shared_ptr<StreamOut>* result) override;
    ndk::ScopedAStatus populateConnectedDevicePort(
            ::aidl::android::media::audio::common::AudioPort* audioPort,
            int32_t nextPortId) override;
    ndk::ScopedAStatus calculateBufferSizeFrames(
            const ::aidl::android::media::audio::common::AudioFormatDescription& format,
            const ::aidl::android::media::audio::common::AudioIoFlags& flags, int32_t latencyMs,
            int32_t sampleRateHz, int32_t* bufferSizeFrames) override;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
