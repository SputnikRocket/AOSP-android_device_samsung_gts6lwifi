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

#define LOG_TAG "AHAL_SoundTrigger"

#include "SoundTrigger.h"

#include <strings.h>
#include <sys/mman.h>

#include <thread>
#include <utility>

#include <aidl/android/media/audio/common/AudioConfig.h>
#include <aidl/android/media/soundtrigger/AudioCapabilities.h>
#include <aidl/android/media/soundtrigger/RecognitionMode.h>
#include <aidl/android/media/soundtrigger/Status.h>
#include <android-base/logging.h>

using aidl::android::hardware::audio::core::gts6lwifi::HotwordDsp;
using aidl::android::media::audio::common::AudioChannelLayout;
using aidl::android::media::audio::common::AudioConfig;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::PcmType;
using aidl::android::media::soundtrigger::ModelParameter;
using aidl::android::media::soundtrigger::ModelParameterRange;
using aidl::android::media::soundtrigger::PhraseRecognitionEvent;
using aidl::android::media::soundtrigger::PhraseRecognitionExtra;
using aidl::android::media::soundtrigger::PhraseSoundModel;
using aidl::android::media::soundtrigger::Properties;
using aidl::android::media::soundtrigger::RecognitionConfig;
using aidl::android::media::soundtrigger::RecognitionEvent;
using aidl::android::media::soundtrigger::RecognitionMode;
using aidl::android::media::soundtrigger::RecognitionStatus;
using aidl::android::media::soundtrigger::SoundModel;
using aidl::android::media::soundtrigger::SoundModelType;
using aidl::android::media::soundtrigger::Status;

namespace aidl::android::hardware::soundtrigger3::gts6lwifi {

namespace {

// Google's hotword models for DSPs, the ones that stock gives this engine
constexpr char kGoogleModelUuid[] = "7038ddc8-30f2-11e6-b0ac-40a8f03d3f15";

constexpr int32_t kVoiceTrigger = static_cast<int32_t>(RecognitionMode::VOICE_TRIGGER);

ndk::ScopedAStatus error(Status status) {
    return ndk::ScopedAStatus::fromServiceSpecificError(static_cast<int32_t>(status));
}

ndk::ScopedAStatus illegalArgument(const char* message) {
    LOG(ERROR) << message;
    return ndk::ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT, message);
}

PhraseRecognitionEvent makeEvent(RecognitionStatus status, int32_t phraseId, bool captures,
                                 const HotwordDsp::Detection& detection) {
    PhraseRecognitionEvent event;
    event.common.status = status;
    event.common.type = SoundModelType::KEYPHRASE;
    event.common.captureAvailable = captures;
    event.common.captureDelayMs = detection.captureDelayMs;
    event.common.capturePreambleMs = detection.capturePreambleMs;
    event.common.recognitionStillActive = status == RecognitionStatus::FORCED;
    AudioConfig config;
    config.base.sampleRate = HotwordDsp::kSampleRate;
    config.base.channelMask = AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
            AudioChannelLayout::LAYOUT_MONO);
    config.base.format.type = AudioFormatType::PCM;
    config.base.format.pcm = PcmType::INT_16_BIT;
    event.common.audioConfig = config;
    PhraseRecognitionExtra extra;
    extra.id = phraseId;
    extra.recognitionModes = kVoiceTrigger;
    extra.confidenceLevel = detection.score;
    event.phraseExtras.push_back(std::move(extra));
    return event;
}

// On a thread of its own: unloading the model waits for the DSP's, and Android
// may hold a lock as it does, or as it calls this HAL, which its callback needs
void deliver(std::shared_ptr<ISoundTriggerHwCallback> callback, int32_t modelHandle,
             PhraseRecognitionEvent event) {
    std::thread([callback = std::move(callback), modelHandle, event = std::move(event)] {
        callback->phraseRecognitionCallback(modelHandle, event);
    }).detach();
}

}  // namespace

SoundTrigger::SoundTrigger(std::shared_ptr<HotwordDsp> dsp)
    : mDsp(std::move(dsp)), mDeathRecipient(AIBinder_DeathRecipient_new(onClientDied)) {}

SoundTrigger::~SoundTrigger() {
    mDsp->unload();
}

ndk::ScopedAStatus SoundTrigger::getProperties(Properties* _aidl_return) {
    Properties properties;
    properties.implementor = "The Android Open Source Project";
    properties.description = "Hotwords on the CS48L33's DSP";
    properties.version = 1;
    properties.uuid = "f4ddfa04-4959-453c-b0a7-90bbedbd7e05";
    properties.maxSoundModels = 1;
    properties.maxKeyPhrases = 1;
    properties.maxUsers = 1;
    properties.recognitionModes = kVoiceTrigger;
    // Recordings go through the ADSP, beside the codec's DSP
    properties.concurrentCapture = true;
    *_aidl_return = std::move(properties);
    return ndk::ScopedAStatus::ok();
}

// Nothing here waits for resources that other models or apps have
ndk::ScopedAStatus SoundTrigger::registerGlobalCallback(
        const std::shared_ptr<ISoundTriggerHwGlobalCallback>& /*callback*/) {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus SoundTrigger::loadSoundModel(
        const SoundModel& /*soundModel*/,
        const std::shared_ptr<ISoundTriggerHwCallback>& /*callback*/, int32_t* /*_aidl_return*/) {
    LOG(ERROR) << __func__ << ": the DSP only knows hotwords";
    return error(Status::OPERATION_NOT_SUPPORTED);
}

ndk::ScopedAStatus SoundTrigger::loadPhraseSoundModel(
        const PhraseSoundModel& soundModel,
        const std::shared_ptr<ISoundTriggerHwCallback>& callback, int32_t* _aidl_return) {
    const SoundModel& common = soundModel.common;
    if (callback == nullptr) return illegalArgument("no callback");
    if (strcasecmp(common.vendorUuid.c_str(), kGoogleModelUuid) != 0) {
        LOG(ERROR) << __func__ << ": a model for another detector, " << common.vendorUuid;
        return error(Status::OPERATION_NOT_SUPPORTED);
    }
    if (soundModel.phrases.size() != 1) return illegalArgument("not one phrase");
    if (common.dataSize <= 0 || !common.data.has_value()) return illegalArgument("an empty model");

    std::lock_guard<std::mutex> d(mDspLock);
    {
        std::lock_guard<std::mutex> l(mLock);
        if (mModel.has_value()) return error(Status::RESOURCE_CONTENTION);
    }
    const auto size = static_cast<size_t>(common.dataSize);
    void* const data = mmap(nullptr, size, PROT_READ, MAP_SHARED, common.data->get(), 0);
    if (data == MAP_FAILED) {
        PLOG(ERROR) << __func__ << ": cannot map the model";
        return illegalArgument("an unreadable model");
    }
    const bool loaded = mDsp->load(static_cast<const uint8_t*>(data), size);
    munmap(data, size);
    if (!loaded) return error(Status::RESOURCE_CONTENTION);

    {
        std::lock_guard<std::mutex> l(mLock);
        mModel = Model{
                .handle = mNextHandle++,
                .phraseId = soundModel.phrases[0].id,
                .callback = callback,
                .active = false,
                .captures = false,
        };
        *_aidl_return = mModel->handle;
    }
    AIBinder_linkToDeath(callback->asBinder().get(), mDeathRecipient.get(), this);
    LOG(DEBUG) << __func__ << ": \"" << soundModel.phrases[0].text << "\", " << size << " bytes";
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus SoundTrigger::unloadSoundModel(int32_t modelHandle) {
    std::lock_guard<std::mutex> d(mDspLock);
    std::shared_ptr<ISoundTriggerHwCallback> callback;
    {
        std::lock_guard<std::mutex> l(mLock);
        if (!isLoaded(modelHandle)) return ndk::ScopedAStatus::ok();
        callback = std::move(mModel->callback);
        mModel.reset();
    }
    AIBinder_unlinkToDeath(callback->asBinder().get(), mDeathRecipient.get(), this);
    mDsp->unload();
    return ndk::ScopedAStatus::ok();
}

void SoundTrigger::onClientDied(void* cookie) {
    auto* const self = static_cast<SoundTrigger*>(cookie);
    std::lock_guard<std::mutex> d(self->mDspLock);
    {
        std::lock_guard<std::mutex> l(self->mLock);
        // The model may be gone by now, and another client's in its place
        if (!self->mModel.has_value() ||
            AIBinder_isAlive(self->mModel->callback->asBinder().get())) {
            return;
        }
        LOG(WARNING) << __func__ << ": unloading its model";
        self->mModel.reset();
    }
    self->mDsp->unload();
}

ndk::ScopedAStatus SoundTrigger::startRecognition(int32_t modelHandle, int32_t /*deviceHandle*/,
                                                  int32_t /*ioHandle*/,
                                                  const RecognitionConfig& config) {
    std::lock_guard<std::mutex> d(mDspLock);
    {
        std::lock_guard<std::mutex> l(mLock);
        if (!isLoaded(modelHandle)) return illegalArgument("no such model");
        if (mModel->active) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
        mModel->active = true;
        mModel->captures = config.captureRequested;
    }
    if (!mDsp->listen(config.captureRequested,
                      [this, modelHandle](const HotwordDsp::Detection& detection) {
                          onDetection(modelHandle, detection);
                      })) {
        std::lock_guard<std::mutex> l(mLock);
        mModel->active = false;
        return error(Status::RESOURCE_CONTENTION);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus SoundTrigger::stopRecognition(int32_t modelHandle) {
    std::lock_guard<std::mutex> d(mDspLock);
    {
        std::lock_guard<std::mutex> l(mLock);
        if (!isLoaded(modelHandle) || !mModel->active) return ndk::ScopedAStatus::ok();
        mModel->active = false;
    }
    mDsp->stopListening();
    return ndk::ScopedAStatus::ok();
}

// On the DSP's thread
void SoundTrigger::onDetection(int32_t modelHandle, const HotwordDsp::Detection& detection) {
    std::shared_ptr<ISoundTriggerHwCallback> callback;
    PhraseRecognitionEvent event;
    {
        std::lock_guard<std::mutex> l(mLock);
        if (!isLoaded(modelHandle) || !mModel->active) return;
        mModel->active = false;
        callback = mModel->callback;
        event = makeEvent(RecognitionStatus::SUCCESS, mModel->phraseId, mModel->captures,
                          detection);
    }
    deliver(std::move(callback), modelHandle, std::move(event));
}

ndk::ScopedAStatus SoundTrigger::forceRecognitionEvent(int32_t modelHandle) {
    std::shared_ptr<ISoundTriggerHwCallback> callback;
    PhraseRecognitionEvent event;
    {
        std::lock_guard<std::mutex> l(mLock);
        if (!isLoaded(modelHandle)) return illegalArgument("no such model");
        if (!mModel->active) return ndk::ScopedAStatus::ok();
        callback = mModel->callback;
        event = makeEvent(RecognitionStatus::FORCED, mModel->phraseId, false, {});
    }
    deliver(std::move(callback), modelHandle, std::move(event));
    return ndk::ScopedAStatus::ok();
}

// The detector has no settings
ndk::ScopedAStatus SoundTrigger::queryParameter(int32_t /*modelHandle*/,
                                                ModelParameter /*modelParam*/,
                                                std::optional<ModelParameterRange>* _aidl_return) {
    _aidl_return->reset();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus SoundTrigger::getParameter(int32_t /*modelHandle*/,
                                              ModelParameter /*modelParam*/,
                                              int32_t* /*_aidl_return*/) {
    return illegalArgument("the detector has no settings");
}

ndk::ScopedAStatus SoundTrigger::setParameter(int32_t /*modelHandle*/,
                                              ModelParameter /*modelParam*/, int32_t /*value*/) {
    return illegalArgument("the detector has no settings");
}

}  // namespace aidl::android::hardware::soundtrigger3::gts6lwifi
