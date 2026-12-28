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
#include <utility>

#include <aidl/android/media/audio/common/AudioInputFlags.h>
#include <aidl/android/media/audio/common/AudioOutputFlags.h>
#include <android-base/logging.h>

#include "SoundCard.h"
#include "StreamInHotword.h"
#include "StreamInMics.h"
#include "StreamOutDisplayPort.h"
#include "StreamOutDisplayPortOffload.h"

using aidl::android::hardware::audio::common::SinkMetadata;
using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::media::audio::common::AudioFormatDescription;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::AudioInputFlags;
using aidl::android::media::audio::common::AudioIoFlags;
using aidl::android::media::audio::common::AudioOffloadInfo;
using aidl::android::media::audio::common::AudioOutputFlags;
using aidl::android::media::audio::common::AudioPort;
using aidl::android::media::audio::common::AudioPortConfig;
using aidl::android::media::audio::common::MicrophoneInfo;

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

bool hasOutputFlag(const AudioIoFlags& flags, AudioOutputFlags flag) {
    return flags.getTag() == AudioIoFlags::Tag::output &&
           (flags.get<AudioIoFlags::Tag::output>() & (1 << static_cast<int32_t>(flag))) != 0;
}

bool hasInputFlag(const AudioIoFlags& flags, AudioInputFlags flag) {
    return flags.getTag() == AudioIoFlags::Tag::input &&
           (flags.get<AudioIoFlags::Tag::input>() & (1 << static_cast<int32_t>(flag))) != 0;
}

// The speakers' PCM for an output's flags; null for the display's
const SpeakerPcm* speakerPcmFor(const AudioIoFlags& flags) {
    if (hasOutputFlag(flags, AudioOutputFlags::PRIMARY)) return &kSpeakerPcmFast;
    if (hasOutputFlag(flags, AudioOutputFlags::DEEP_BUFFER)) return &kSpeakerPcmDeep;
    if (hasOutputFlag(flags, AudioOutputFlags::DIRECT) &&
        !hasOutputFlag(flags, AudioOutputFlags::COMPRESS_OFFLOAD)) {
        return &kSpeakerPcmMultichannel;
    }
    return nullptr;
}

// A speakers' output's: its buffer, and the tuning's delay
int32_t speakerLatencyMs(const SpeakerPcm& pcm, int32_t rate) {
    const auto frames = pcm.periodFrames * pcm.periodCount +
                        static_cast<unsigned int>(SpeakerTuner::kLatencyFrames);
    return static_cast<int32_t>(frames * 1000 / static_cast<unsigned int>(std::max(rate, 1)));
}

}  // namespace

PrimaryModule::PrimaryModule(std::unique_ptr<Configuration>&& config,
                             std::shared_ptr<MicInput> micInput,
                             std::shared_ptr<HotwordDsp> hotwordDsp)
    : Module(Type::DEFAULT, std::move(config)),
      mRotation(std::make_shared<RotationState>(ScreenRotation::DEG_0)),
      mAmps(std::make_shared<SpeakerAmps>()),
      mMicInput(std::move(micInput)),
      mHotwordDsp(std::move(hotwordDsp)),
      mEcho(std::make_shared<EchoReference>()) {}

// Android reports the rotation when ro.audio.monitorRotation is set
ndk::ScopedAStatus PrimaryModule::updateScreenRotation(ScreenRotation rotation) {
    LOG(DEBUG) << __func__ << ": " << toString(rotation);
    mRotation->store(rotation);
    return ndk::ScopedAStatus::ok();
}

// Android connects an external display's speakers, the module's only external
// device. Their port has its one format from the audio policy configuration,
// so there is nothing to fill in, but AOSP's default refuses the connection.
ndk::ScopedAStatus PrimaryModule::populateConnectedDevicePort(AudioPort* audioPort,
                                                              int32_t /*nextPortId*/) {
    LOG(DEBUG) << __func__ << ": " << audioPort->toString();
    return ndk::ScopedAStatus::ok();
}

// The two microphones, on the CS48L33 codec, or what its DSP heard as it
// detected a hotword
ndk::ScopedAStatus PrimaryModule::createInputStream(StreamContext&& context,
                                                    const SinkMetadata& sinkMetadata,
                                                    const std::vector<MicrophoneInfo>& microphones,
                                                    std::shared_ptr<StreamIn>* result) {
    if (context.isMmap()) {
        LOG(ERROR) << __func__ << ": MMAP streams are not supported";
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    if (hasInputFlag(context.getFlags(), AudioInputFlags::HW_HOTWORD)) {
        return createStreamInstance<StreamInHotword>(result, std::move(context), sinkMetadata,
                                                     microphones, mHotwordDsp);
    }
    return createStreamInstance<StreamInMics>(result, std::move(context), sinkMetadata, microphones,
                                              mMicInput, mEcho);
}

ndk::ScopedAStatus PrimaryModule::createOutputStream(
        StreamContext&& context, const SourceMetadata& sourceMetadata,
        const std::optional<AudioOffloadInfo>& offloadInfo, std::shared_ptr<StreamOut>* result) {
    if (context.isMmap()) {
        LOG(ERROR) << __func__ << ": MMAP streams are not supported";
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    // The primary, deep buffer and multichannel outputs play the speakers;
    // the others, an external display's (audio_policy_configuration.xml)
    if (hasOutputFlag(context.getFlags(), AudioOutputFlags::COMPRESS_OFFLOAD)) {
        return createStreamInstance<StreamOutDisplayPortOffload>(result, std::move(context),
                                                                 sourceMetadata, offloadInfo);
    }
    const SpeakerPcm* pcm = speakerPcmFor(context.getFlags());
    if (pcm == nullptr) {
        return createStreamInstance<StreamOutDisplayPort>(result, std::move(context),
                                                          sourceMetadata, offloadInfo, mEcho);
    }
    return createStreamInstance<StreamOutSpeakers>(result, std::move(context), sourceMetadata,
                                                   offloadInfo, *pcm, mRotation, mAmps, mEcho);
}

// The sound card's buffer, and the speakers' tuning's delay
int32_t PrimaryModule::getNominalLatencyMs(const AudioPortConfig& portConfig) {
    const int32_t rate = portConfig.sampleRate.has_value() ? portConfig.sampleRate->value : 48000;
    const SpeakerPcm* pcm =
            portConfig.flags.has_value() ? speakerPcmFor(*portConfig.flags) : nullptr;
    return pcm != nullptr ? speakerLatencyMs(*pcm, rate)
                          : static_cast<int32_t>(kPeriodFrames * kPeriodCount * 1000 /
                                                 static_cast<unsigned int>(std::max(rate, 1)));
}

// AudioFlinger's buffer: a period of the output's PCM, so that its mixer
// writes, and its record thread reads, a period at a time: 10 ms for the
// primary output, where its fast mixer runs. AOSP's default rounds the
// nominal latency up to a power of two: here more than the sound card's
// whole buffer, so that each write would wait out every period. For
// compressed data, a fragment of the ADSP's buffer, in bytes.
ndk::ScopedAStatus PrimaryModule::calculateBufferSizeFrames(const AudioFormatDescription& format,
                                                            const AudioIoFlags& flags,
                                                            int32_t latencyMs, int32_t sampleRateHz,
                                                            int32_t* bufferSizeFrames) {
    if (StreamOutDisplayPortOffload::isSupported(format)) {
        *bufferSizeFrames = static_cast<int32_t>(StreamOutDisplayPortOffload::kFragmentSize);
        return ndk::ScopedAStatus::ok();
    }
    if (format.type != AudioFormatType::PCM) {
        return Module::calculateBufferSizeFrames(format, flags, latencyMs, sampleRateHz,
                                                 bufferSizeFrames);
    }
    if (hasInputFlag(flags, AudioInputFlags::HW_HOTWORD)) {
        *bufferSizeFrames = StreamInHotword::kBufferFrames;
        return ndk::ScopedAStatus::ok();
    }
    const SpeakerPcm* pcm = speakerPcmFor(flags);
    *bufferSizeFrames = static_cast<int32_t>(pcm != nullptr ? pcm->periodFrames : kPeriodFrames);
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
