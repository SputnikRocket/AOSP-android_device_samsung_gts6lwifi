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

#define LOG_TAG "AHAL_GtsUsb"

#include "UsbModule.h"

#include <algorithm>
#include <utility>

#include <android-base/logging.h>

#include "SoundCard.h"
#include "StreamOutUsb.h"

using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::media::audio::common::AudioFormatDescription;
using aidl::android::media::audio::common::AudioIoFlags;
using aidl::android::media::audio::common::AudioOffloadInfo;
using aidl::android::media::audio::common::AudioPort;
using aidl::android::media::audio::common::AudioProfile;

namespace aidl::android::hardware::audio::core::gts6lwifi {

UsbModule::UsbModule(std::unique_ptr<Configuration>&& config) : ModuleUsbBase(std::move(config)) {}

ndk::ScopedAStatus UsbModule::createOutputStream(StreamContext&& context,
                                                 const SourceMetadata& sourceMetadata,
                                                 const std::optional<AudioOffloadInfo>& offloadInfo,
                                                 std::shared_ptr<StreamOut>* result) {
    if (offloadInfo.has_value() ||
        !StreamOutUsb::isForDsp(context.getFormat(), context.getChannelLayout(),
                                context.getSampleRate())) {
        return ModuleUsbBase::createOutputStream(std::move(context), sourceMetadata, offloadInfo,
                                                 result);
    }
    return createStreamInstance<StreamOutUsb>(result, std::move(context), sourceMetadata);
}

// Android mixes in one of the formats that this gives it: with the switch on,
// only in the ADSP's, if the headphones have it
ndk::ScopedAStatus UsbModule::populateConnectedDevicePort(AudioPort* audioPort,
                                                          int32_t nextPortId) {
    if (auto status = ModuleUsbBase::populateConnectedDevicePort(audioPort, nextPortId);
        !status.isOk()) {
        return status;
    }
    if (audioPort->flags.getTag() != AudioIoFlags::Tag::output) return ndk::ScopedAStatus::ok();
    for (const AudioProfile& profile : audioPort->profiles) {
        for (const auto& layout : profile.channelMasks) {
            for (const int rate : profile.sampleRates) {
                if (!StreamOutUsb::isForDsp(profile.format, layout, rate)) continue;
                AudioProfile dspProfile = profile;
                dspProfile.channelMasks = {layout};
                dspProfile.sampleRates = {rate};
                audioPort->profiles = {std::move(dspProfile)};
                return ndk::ScopedAStatus::ok();
            }
        }
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus UsbModule::calculateBufferSizeFrames(const AudioFormatDescription& format,
                                                        const AudioIoFlags& flags,
                                                        int32_t latencyMs, int32_t sampleRateHz,
                                                        int32_t* bufferSizeFrames) {
    if (flags.getTag() == AudioIoFlags::Tag::output &&
        StreamOutUsb::isForDsp(format, StreamOutUsb::kChannelLayout, sampleRateHz)) {
        *bufferSizeFrames = kPeriodFrames;
        return ndk::ScopedAStatus::ok();
    }
    return ModuleUsbBase::calculateBufferSizeFrames(format, flags, latencyMs, sampleRateHz,
                                                    bufferSizeFrames);
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
