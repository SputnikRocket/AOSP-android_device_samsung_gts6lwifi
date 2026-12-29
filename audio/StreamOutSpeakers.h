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

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <aidl/android/hardware/audio/core/IModule.h>
#include <android-base/thread_annotations.h>

#include "ChannelBed.h"
#include "EchoCanceller.h"
#include "GravitySensor.h"
#include "SoundCard.h"
#include "SpeakerAmps.h"
#include "SpeakerDsp.h"
#include "SpeakerRouting.h"
#include "SurroundControl.h"
#include "SurroundSound.h"
#include "core-impl/Stream.h"

struct pcm;

namespace aidl::android::hardware::audio::core::gts6lwifi {

using ScreenRotation = IModule::ScreenRotation;

// The screen's rotation from its natural (landscape) orientation, as Android
// reports it to the module. The module writes it, its streams read it.
using RotationState = std::atomic<ScreenRotation>;

// The four speakers, as one stream: Android's stereo, or one app's sound with
// more channels, on the four corners of the screen, with the surround sound
// for media; mapped onto the speakers by the screen's rotation, with their
// tuning for the volume.
class StreamOutSpeakers final : public StreamOut,
                                public StreamCommonImpl,
                                public StreamOutHwVolumeHelper {
  public:
    friend class ndk::SharedRefBase;

    StreamOutSpeakers(
            StreamContext&& context,
            const ::aidl::android::hardware::audio::common::SourceMetadata& sourceMetadata,
            const std::optional<::aidl::android::media::audio::common::AudioOffloadInfo>&
                    offloadInfo,
            const SpeakerPcm& pcm, std::shared_ptr<const RotationState> rotation,
            std::shared_ptr<SpeakerAmps> amps, std::shared_ptr<EchoReference> echo,
            std::shared_ptr<GravitySensor> gravity);
    ~StreamOutSpeakers();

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
    ndk::ScopedAStatus updateMetadata(
            const ::aidl::android::hardware::audio::common::SourceMetadata& sourceMetadata)
            override;
    void updateVolumeStep(
            const ::aidl::android::hardware::audio::common::SourceMetadata& sourceMetadata);
    // The channels' volumes, for a direct output only: AudioFlinger's mixer
    // applies them to the others
    ndk::ScopedAStatus getHwVolume(std::vector<float>* _aidl_return) override;
    ndk::ScopedAStatus setHwVolume(const std::vector<float>& in_channelVolumes) override;

    bool isSupported() const;
    void openPcm();
    void closePcm(bool lost = false);  // lost: the sound card is gone
    Routing currentRouting() const;
    void applyHwVolume();
    void applySurround(size_t frameCount);
    void applyPitch(Rotation rotation);
    void tellEchoCanceller(const Routing& routing, size_t frameCount);
    void reserve(size_t frameCount);
    ::android::status_t play(size_t frameCount);
    size_t processingLatencyFrames() const {
        return (mTuningEnabled ? SpeakerTuner::kLatencyFrames : 0) +
               (mSurround != nullptr ? mSurround->latencyFrames() : 0);
    }

    const SpeakerPcm mPcmConfig;
    const std::shared_ptr<const RotationState> mRotation;
    const std::shared_ptr<SpeakerAmps> mAmps;
    const int mSampleRate;
    std::atomic<int> mVolumeStep = static_cast<int>(kVolumeSteps) - 1;
    SurroundControl mSurroundControl;
    std::mutex mVolumeLock;
    std::vector<float> mChannelVolumes GUARDED_BY(mVolumeLock);

    // Used on the worker thread only
    struct pcm* mPcm = nullptr;
    bool mStarted = false;  // without a PCM: play nothing, in real time
    PcmRetry mRetry;
    ChannelBed mBed;
    std::unique_ptr<SurroundSound> mSurround;  // null but for media
    GravitySensor::Reader mGravity;
    SpeakerRouter mRouter;
    std::unique_ptr<SpeakerTuner> mTuner;
    bool mTuningEnabled = true;  // vendor.audio.speaker_tuning, read at each start
    // The sound on its way: the bed, the corners of the screen, the speakers,
    // and what the sound card takes
    std::vector<float> mBedFrames;
    std::vector<float> mCornerFrames;
    std::vector<float> mSpeakerFrames;
    std::vector<int32_t> mBuffer;
    EchoReference::Player mEcho;
    std::vector<float> mEchoFrames;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
