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

#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include <android-base/thread_annotations.h>

#include "MicInput.h"

struct compress;

namespace aidl::android::hardware::audio::core::gts6lwifi {

// The microphone codec's own DSP, which listens for a hotword by itself, while
// the processor and the ADSP sleep, and keeps what it heard. It runs stock's
// firmware (Cirrus's voice control, cirrus/cs48l32-dsp1-ctrl.wmfw and .bin in
// /vendor/firmware), whose second trigger engine takes a hotword model for
// Google's detector. The model comes from the app that listens.
//
// The sound card has a compressed stream of what the DSP heard. Its data comes
// after a detection, the hotword included, and its first interrupt is the
// detection's, which wakes the tablet.
class HotwordDsp {
  public:
    static constexpr int kSampleRate = 16000;  // mono, 16-bit

    struct Detection {
        int32_t captureDelayMs;     // from the hotword's end to the first sample
        int32_t capturePreambleMs;  // of the captured sound before the hotword's end
        int32_t score;              // 0 to 100
    };
    using Listener = std::function<void(const Detection&)>;

    explicit HotwordDsp(std::shared_ptr<MicInput> input);
    ~HotwordDsp();

    HotwordDsp(const HotwordDsp&) = delete;
    HotwordDsp& operator=(const HotwordDsp&) = delete;

    // One model at a time. False if the DSP can't take it.
    bool load(const uint8_t* model, size_t size);
    void unload();

    // Listens until a detection, which it tells the listener of from a thread
    // of its own. After one, with `captures`, a stream may read what was heard;
    // listening again waits for the stream to end. If the sound card goes, with
    // the ADSP, the DSP listens on once it is back. False if it doesn't start.
    bool listen(bool captures, Listener listener);
    void stopListening();

    // For the stream of what was heard: false, or no bytes, if there is nothing
    // (more) to read
    bool openCapture();
    size_t readCapture(void* buffer, size_t size);
    void closeCapture();

  private:
    // Stock's, in bytes: the DSP has three to a word, a sample and a half
    static constexpr size_t kFragmentSize = 786;
    static constexpr size_t kFragmentCount = 64;

    enum class Start { PENDING, OK, FAILED };
    struct Request {
        bool captures;
        Listener listener;
    };

    void loop();
    bool loadFirmware();
    bool startStream();
    struct compress* openStream();
    void stopStream();
    std::optional<Detection> waitForDetection(struct compress* stream);
    void waitForReader() REQUIRES(mLock);

    const std::shared_ptr<MicInput> mInput;

    std::vector<uint8_t> mModel;  // set while the thread doesn't run
    std::thread mThread;

    std::mutex mReadLock;  // while a stream reads; taken before mLock
    std::array<uint8_t, kFragmentSize> mFragment GUARDED_BY(mReadLock);
    size_t mFragmentBegin GUARDED_BY(mReadLock) = 0;
    size_t mFragmentEnd GUARDED_BY(mReadLock) = 0;

    std::mutex mLock;
    std::condition_variable_any mChanged;
    std::optional<Request> mRequest GUARDED_BY(mLock);
    Start mStart GUARDED_BY(mLock) = Start::PENDING;
    struct compress* mStream GUARDED_BY(mLock) = nullptr;  // the thread opens and closes it
    bool mStopped GUARDED_BY(mLock) = false;               // by stopListening()
    bool mCaptures GUARDED_BY(mLock) = false;              // a stream may read it
    bool mReads GUARDED_BY(mLock) = false;                 // a stream does
    bool mExit GUARDED_BY(mLock) = false;

    bool mLoaded = false;  // the DSP has the firmware and the model; the thread's
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
