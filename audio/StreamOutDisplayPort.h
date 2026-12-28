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

#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <android-base/thread_annotations.h>

#include "EchoCanceller.h"
#include "SoundCard.h"
#include "core-impl/Stream.h"

struct pcm;

namespace aidl::android::hardware::audio::core::gts6lwifi {

// DisplayPort carries one format at a time, that of the output which starts it:
// the ADSP converts the others' to it. An app's own (direct) sound is to go out
// as it is, so Android's mixer leaves the display to it as it starts, for a
// moment, and then plays along.
class DisplayPortOwner {
  public:
    // The mixer's output: whether it is to close its PCM, or leave it closed
    bool isTaken() const;
    void setMixerOpen(bool open);

    // The direct output's, around opening its PCM. Waits for the mixer's to
    // be closed, which takes a period or two.
    void take();
    void giveBack();

  private:
    mutable std::mutex mLock;
    std::condition_variable mMixerClosed;
    bool mTaken GUARDED_BY(mLock) = false;
    bool mMixerOpen GUARDED_BY(mLock) = false;
};

// An external display's speakers, over DisplayPort, through the ADSP to the
// DisplayPort controller: Android's stereo, or directly, one app's sound with
// more channels, or in a finer format, as the display takes it
// (DisplayFormats.h)
class StreamOutDisplayPort final : public StreamOut,
                                   public StreamCommonImpl,
                                   public StreamOutHwVolumeHelper {
  public:
    friend class ndk::SharedRefBase;

    StreamOutDisplayPort(
            StreamContext&& context,
            const ::aidl::android::hardware::audio::common::SourceMetadata& sourceMetadata,
            const std::optional<::aidl::android::media::audio::common::AudioOffloadInfo>&
                    offloadInfo,
            bool direct, std::shared_ptr<DisplayPortOwner> owner,
            std::shared_ptr<SharedPcm> sharedPcm, std::shared_ptr<EchoReference> echo);
    ~StreamOutDisplayPort();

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

    // Nobody applies the volume to an app's own sound but the HAL
    ndk::ScopedAStatus getHwVolume(std::vector<float>* _aidl_return) override;
    ndk::ScopedAStatus setHwVolume(const std::vector<float>& in_channelVolumes) override;

  private:
    // One of the sound card's PCMs, two of the ADSP's streams
    struct Pcm {
        unsigned int device;
        const char* routeControl;  // the ADSP's route from it to the display
    };
    static const Pcm kMixerPcm;
    static const Pcm kDirectPcm;

    void onClose(StreamDescriptor::State) override { defaultOnClose(); }
    bool isSupported() const;
    void openPcm();
    void closePcm();
    const void* toDisplay(const void* buffer, size_t frameCount);
    void tellEchoCanceller(const void* frames, size_t frameCount);

    const bool mDirect;
    const Pcm& mPcmDevice;
    const std::shared_ptr<DisplayPortOwner> mOwner;
    const std::shared_ptr<SharedPcm> mSharedPcm;  // the direct output's
    const int mSampleRate;
    const size_t mChannels;
    const bool m16Bit;    // to the sound card: otherwise 24 bits in 32
    const bool mIsFloat;  // from Android
    const unsigned int mPeriodFrames;

    std::mutex mVolumeLock;
    std::vector<float> mChannelVolumes GUARDED_BY(mVolumeLock);

    // Used on the worker thread only
    struct pcm* mPcm = nullptr;
    bool mStarted = false;  // without a PCM: play nothing, in real time
    PcmRetry mRetry;
    EchoReference::Player mEcho;
    std::vector<float> mSamples;   // Android's, in its order of the channels
    std::vector<float> mOrdered;   // in the ADSP's, at their volume
    std::vector<int32_t> mFrames;  // for the sound card, of either size
    std::vector<float> mEchoFrames;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
