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

#define LOG_TAG "AHAL_PrimaryModule"

#include "PrimaryModule.h"

#include <algorithm>

#include <aidl/android/media/audio/common/AudioOutputFlags.h>
#include <android-base/logging.h>

#include "SoundCard.h"
#include "StreamInMics.h"
#include "StreamOutDisplayPort.h"

using aidl::android::hardware::audio::common::SinkMetadata;
using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::media::audio::common::AudioFormatDescription;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::AudioIoFlags;
using aidl::android::media::audio::common::AudioOffloadInfo;
using aidl::android::media::audio::common::AudioOutputFlags;
using aidl::android::media::audio::common::AudioPortConfig;
using aidl::android::media::audio::common::MicrophoneInfo;

namespace aidl::android::hardware::audio::core::gts6lwifi {

PrimaryModule::PrimaryModule(std::unique_ptr<Configuration>&& config)
    : Module(Type::DEFAULT, std::move(config)),
      mRotation(std::make_shared<RotationState>(ScreenRotation::DEG_0)),
      mAmps(std::make_shared<SpeakerAmps>()) {}

// Android reports the rotation when ro.audio.monitorRotation is set
ndk::ScopedAStatus PrimaryModule::updateScreenRotation(ScreenRotation rotation) {
    LOG(DEBUG) << __func__ << ": " << toString(rotation);
    mRotation->store(rotation);
    return ndk::ScopedAStatus::ok();
}

// The two microphones, on the CS48L33 codec
ndk::ScopedAStatus PrimaryModule::createInputStream(StreamContext&& context,
                                                    const SinkMetadata& sinkMetadata,
                                                    const std::vector<MicrophoneInfo>& microphones,
                                                    std::shared_ptr<StreamIn>* result) {
    if (context.isMmap()) {
        LOG(ERROR) << __func__ << ": MMAP streams are not supported";
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    return createStreamInstance<StreamInMics>(result, std::move(context), sinkMetadata, microphones);
}

ndk::ScopedAStatus PrimaryModule::createOutputStream(
        StreamContext&& context, const SourceMetadata& sourceMetadata,
        const std::optional<AudioOffloadInfo>& offloadInfo, std::shared_ptr<StreamOut>* result) {
    if (context.isMmap()) {
        LOG(ERROR) << __func__ << ": MMAP streams are not supported";
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    // The primary output plays the speakers; the other, an external
    // display's (audio_policy_configuration.xml)
    const AudioIoFlags flags = context.getFlags();
    const bool primary = flags.getTag() == AudioIoFlags::Tag::output &&
                         (flags.get<AudioIoFlags::Tag::output>() &
                          (1 << static_cast<int32_t>(AudioOutputFlags::PRIMARY))) != 0;
    if (!primary) {
        return createStreamInstance<StreamOutDisplayPort>(result, std::move(context),
                                                          sourceMetadata, offloadInfo);
    }
    return createStreamInstance<StreamOutSpeakers>(result, std::move(context), sourceMetadata,
                                                   offloadInfo, mRotation, mAmps);
}

// The sound card's buffer, and the speakers' tuning's delay
int32_t PrimaryModule::getNominalLatencyMs(const AudioPortConfig& portConfig) {
    const int32_t rate = portConfig.sampleRate.has_value() ? portConfig.sampleRate->value : 48000;
    int32_t frames = static_cast<int32_t>(kPeriodFrames * kPeriodCount);
    if (portConfig.flags.has_value() && portConfig.flags->getTag() == AudioIoFlags::Tag::output &&
        (portConfig.flags->get<AudioIoFlags::Tag::output>() &
         (1 << static_cast<int32_t>(AudioOutputFlags::PRIMARY))) != 0) {
        frames += static_cast<int32_t>(SpeakerTuner::kLatencyFrames);
    }
    return frames * 1000 / std::max(rate, 1);
}

// AudioFlinger's buffer: a period of the sound card's, so that its mixer
// writes, and its record thread reads, a period at a time. AOSP's default
// rounds the nominal latency up to a power of two: here more than the sound
// card's whole buffer, so that each write would wait out every period.
ndk::ScopedAStatus PrimaryModule::calculateBufferSizeFrames(const AudioFormatDescription& format,
                                                            int32_t latencyMs, int32_t sampleRateHz,
                                                            int32_t* bufferSizeFrames) {
    if (format.type != AudioFormatType::PCM) {
        return Module::calculateBufferSizeFrames(format, latencyMs, sampleRateHz, bufferSizeFrames);
    }
    *bufferSizeFrames = kPeriodFrames;
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
