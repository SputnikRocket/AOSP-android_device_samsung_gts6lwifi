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

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>

#include <aidl/android/hardware/soundtrigger3/BnSoundTriggerHw.h>
#include <android-base/thread_annotations.h>

#include "HotwordDsp.h"

namespace aidl::android::hardware::soundtrigger3::gts6lwifi {

// Android's sound trigger HAL: hotwords, which the microphones' codec listens
// for (HotwordDsp.h). It runs in the audio HAL's process, whose stream of what
// was heard (StreamInHotword.h) reads it from the same DSP.
class SoundTrigger final : public BnSoundTriggerHw {
  public:
    explicit SoundTrigger(std::shared_ptr<audio::core::gts6lwifi::HotwordDsp> dsp);
    ~SoundTrigger();

    ndk::ScopedAStatus getProperties(media::soundtrigger::Properties* _aidl_return) override;
    ndk::ScopedAStatus registerGlobalCallback(
            const std::shared_ptr<ISoundTriggerHwGlobalCallback>& callback) override;
    ndk::ScopedAStatus loadSoundModel(const media::soundtrigger::SoundModel& soundModel,
                                      const std::shared_ptr<ISoundTriggerHwCallback>& callback,
                                      int32_t* _aidl_return) override;
    ndk::ScopedAStatus loadPhraseSoundModel(
            const media::soundtrigger::PhraseSoundModel& soundModel,
            const std::shared_ptr<ISoundTriggerHwCallback>& callback,
            int32_t* _aidl_return) override;
    ndk::ScopedAStatus unloadSoundModel(int32_t modelHandle) override;
    ndk::ScopedAStatus startRecognition(
            int32_t modelHandle, int32_t deviceHandle, int32_t ioHandle,
            const media::soundtrigger::RecognitionConfig& config) override;
    ndk::ScopedAStatus stopRecognition(int32_t modelHandle) override;
    ndk::ScopedAStatus forceRecognitionEvent(int32_t modelHandle) override;
    ndk::ScopedAStatus queryParameter(
            int32_t modelHandle, media::soundtrigger::ModelParameter modelParam,
            std::optional<media::soundtrigger::ModelParameterRange>* _aidl_return) override;
    ndk::ScopedAStatus getParameter(int32_t modelHandle,
                                    media::soundtrigger::ModelParameter modelParam,
                                    int32_t* _aidl_return) override;
    ndk::ScopedAStatus setParameter(int32_t modelHandle,
                                    media::soundtrigger::ModelParameter modelParam,
                                    int32_t value) override;

  private:
    // The one model that the DSP takes
    struct Model {
        int32_t handle;
        int32_t phraseId;
        std::shared_ptr<ISoundTriggerHwCallback> callback;
        bool active;    // recognition runs
        bool captures;  // with what was heard to read afterwards
    };

    // Unloads the model of an Android that has gone
    static void onClientDied(void* cookie);

    bool isLoaded(int32_t modelHandle) const REQUIRES(mLock) {
        return mModel.has_value() && mModel->handle == modelHandle;
    }
    void onDetection(int32_t modelHandle, const audio::core::gts6lwifi::HotwordDsp::Detection&);

    const std::shared_ptr<audio::core::gts6lwifi::HotwordDsp> mDsp;
    const ndk::ScopedAIBinder_DeathRecipient mDeathRecipient;

    std::mutex mDspLock;  // for loading, starting and stopping; taken before mLock
    std::mutex mLock;     // never held for a call to the DSP, which may call onDetection()
    std::optional<Model> mModel GUARDED_BY(mLock);
    int32_t mNextHandle GUARDED_BY(mLock) = 1;
};

}  // namespace aidl::android::hardware::soundtrigger3::gts6lwifi
