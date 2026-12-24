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
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include <android-base/thread_annotations.h>

#include "core-impl/Stream.h"

struct compress;

namespace aidl::android::hardware::audio::core::gts6lwifi {

// Music to an external display's speakers, decoded by the ADSP: Android's
// compressed offload, for the display only. The speakers' tuning runs on
// the processor, so music to them is decoded by Android, and tuned.
class StreamOutDisplayPortOffload final : public StreamOut,
                                          public StreamCommonImpl,
                                          public StreamOutHwVolumeHelper {
  public:
    friend class ndk::SharedRefBase;

    // The ADSP's buffer: 256 KiB, seconds of music at any bit rate
    static constexpr unsigned int kFragmentSize = 32 * 1024;
    static constexpr unsigned int kFragments = 8;

    static bool isSupported(const ::aidl::android::media::audio::common::AudioFormatDescription&);

    StreamOutDisplayPortOffload(
            StreamContext&& context,
            const ::aidl::android::hardware::audio::common::SourceMetadata& sourceMetadata,
            const std::optional<::aidl::android::media::audio::common::AudioOffloadInfo>&
                    offloadInfo);
    ~StreamOutDisplayPortOffload();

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
    // What the notifier thread waits for, to tell the worker
    enum class Wait {
        NONE,
        SPACE,        // room in the buffer: onBufferStateChange
        DRAIN,        // the end of the data: onClipStateChange
        EARLY_DRAIN,  // the end of the track, for the next one: onClipStateChange twice
    };

    // How the last drain left the device
    enum class Drained {
        NONE,
        TRACK,   // stopped, with the DSP's session playing on: start it again
        STREAM,  // the DSP's stream has ended: open another
    };

    struct Request {
        Wait wait = Wait::NONE;
        struct compress* compress = nullptr;  // null with nothing to wait for
    };

    void onClose(StreamDescriptor::State) override { defaultOnClose(); }
    ndk::ScopedAStatus getHwVolume(std::vector<float>* _aidl_return) override {
        return getHwVolumeImpl(_aidl_return);
    }
    ndk::ScopedAStatus setHwVolume(const std::vector<float>& in_channelVolumes) override;
    ndk::ScopedAStatus updateOffloadMetadata(
            const ::aidl::android::hardware::audio::common::AudioOffloadMetadata&
                    in_offloadMetadata) override;

    ::android::status_t openDevice();
    void closeDevice();
    bool startDevice();
    void post(Wait wait, struct compress* compress);
    void cancel();
    void stopNotifier();
    void notifierLoop();
    void waitForSpace(struct compress* compress);
    Drained drainDevice(const Request& request);

    const int mSampleRate;
    std::atomic<int> mVolume;  // the DSP's gain: Q13, 0x2000 for none

    // Used on the worker thread only
    struct compress* mCompress = nullptr;
    bool mStarted = false;      // the device runs: since it opened, or the last track's drain
    bool mWritten = false;      // data written since then
    bool mPaused = false;       // as Android has it
    bool mSpaceWanted = false;  // the worker waits for room
    int64_t mFramesBase = 0;    // played on the devices closed before
    int64_t mFramesPlayed = 0;  // on this one

    std::mutex mLock;
    std::condition_variable_any mCv;
    DriverCallbackInterface* mCallback GUARDED_BY(mLock) = nullptr;
    Request mPending GUARDED_BY(mLock);
    Wait mRunning GUARDED_BY(mLock) = Wait::NONE;
    uint64_t mGeneration GUARDED_BY(mLock) = 0;  // a new one cancels the waits
    Drained mDrained GUARDED_BY(mLock) = Drained::NONE;
    // The track's encoder delay and padding, dropped at its start and end
    uint32_t mDelayFrames GUARDED_BY(mLock) = 0;
    uint32_t mPaddingFrames GUARDED_BY(mLock) = 0;
    bool mExit GUARDED_BY(mLock) = false;
    std::thread mNotifier;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
