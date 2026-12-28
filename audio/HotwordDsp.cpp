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

/*
 * How the DSP is driven follows stock's sound trigger library and its mixer
 * paths (sound_trigger.xml): the firmware takes commands in one control, a bit
 * for each, and tells in another whether an engine has triggered. The library
 * was only read for this; the code is our own.
 */

#define LOG_TAG "AHAL_HotwordDsp"

#include "HotwordDsp.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

#include <android-base/logging.h>
#include <sound/asound.h>
#include <sound/compress_params.h>
#include <tinycompress/tinycompress.h>

#include "CardMixer.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

using namespace std::chrono_literals;

// The sound card's last device, after its nine links with the ADSP
constexpr unsigned int kCard = 0;
constexpr unsigned int kDevice = 9;

// The firmware's controls: the manager's, for the second trigger engine
// (VTE2), and the hotword detector's
constexpr char kCommand[] = "DSP1 Voice Ctrl 13000d SCCMANAGEACKCTRL";
constexpr char kStatus[] = "DSP1 Voice Ctrl 13000d SCC_STATUS";
constexpr char kMicCountControl[] = "DSP1 Voice Ctrl 13000d SCC_NUM_MICS";
constexpr char kScore[] = "DSP1 Voice Ctrl 13000d VTE2_PHRASESCORE";
constexpr char kCaptureDelay[] = "DSP1 Voice Ctrl 13000d VTE2_CAPDELAYMS";
constexpr char kCapturePreamble[] = "DSP1 Voice Ctrl 13000d VTE2_CAPPREAMBLEMS";
constexpr char kModelData[] = "DSP1 Voice Ctrl 41 HOTWORD_MODEL_DATA";

constexpr size_t kModelSize = 90560;  // of kModelData

constexpr int kStartEngine = 1 << 2;
constexpr int kStopEngine = 1 << 3;
constexpr int kAckTrigger = 1 << 7;
constexpr int kStopStreaming = 1 << 13;
constexpr uint32_t kStatusRefused = 1 << 2;
constexpr uint32_t kStatusTriggered = 1 << 17;

// How long an app has to read what was heard, before the DSP forgets it
constexpr auto kReaderTimeout = 5s;
// Before the DSP listens again, when the sound card is gone
constexpr auto kRetryInterval = 1s;
// Between looks at the firmware's status, if it woke the thread for nothing
constexpr auto kSpuriousWait = 20ms;
constexpr int kReadTimeoutMs = 1000;

bool command(CardMixer& mixer, int value) {
    if (!mixer.setValue(kCommand, value)) return false;
    const std::optional<uint32_t> status = mixer.getWord(kStatus);
    if (!status.has_value()) return false;
    if ((*status & kStatusRefused) != 0) {
        LOG(ERROR) << "the DSP refused command " << value;
        return false;
    }
    return true;
}

// The DSP hears both microphones, at 16 kHz, through a rate converter from the
// codec's 48 kHz
void routeMicsToDsp(CardMixer& mixer) {
    mixer.setEnum("Sample Rate 3", "16kHz");
    for (const char* rate : {"DSP1RX1 Rate", "DSP1RX2 Rate", "DSP1RX3 Rate", "DSP1RX4 Rate",
                             "DSP1RX5 Rate", "DSP1RX6 Rate", "DSP1RX7 Rate", "DSP1RX8 Rate"}) {
        mixer.setEnum(rate, "Sample Rate 3");
    }
    mixer.setEnum("ISRC3 FSH", "Sample Rate 1");
    mixer.setEnum("ISRC3 FSL", "Sample Rate 3");
    mixer.setEnum("DSP1RX1 Input 1", "ISRC3DEC1");
    mixer.setEnum("DSP1RX2 Input 1", "ISRC3DEC2");
    mixer.setEnum("DSP1RX4 Input 1", "ISRC3DEC1");
    mixer.setEnum("DSP1RX5 Input 1", "ISRC3DEC2");
}

// What powers the microphones and the rate converter
void enableMics(CardMixer& mixer, bool enable) {
    mixer.setEnum("ISRC3DEC1 Input 1", enable ? "IN1L" : "None");
    mixer.setEnum("ISRC3DEC2 Input 1", enable ? "IN1R" : "None");
    mixer.setValue("DSP1 Trigger Output Switch", enable ? 1 : 0);
}

}  // namespace

HotwordDsp::HotwordDsp(std::shared_ptr<MicInput> input) : mInput(std::move(input)) {}

HotwordDsp::~HotwordDsp() {
    unload();
}

bool HotwordDsp::load(const uint8_t* model, size_t size) {
    unload();
    if (size == 0 || size > kModelSize) {
        LOG(ERROR) << __func__ << ": a model of " << size << " bytes, not of up to " << kModelSize;
        return false;
    }
    mModel.assign(model, model + size);
    mModel.resize(kModelSize);
    if (!loadFirmware()) {
        unload();
        return false;
    }
    mThread = std::thread(&HotwordDsp::loop, this);
    return true;
}

void HotwordDsp::unload() {
    if (mThread.joinable()) {
        {
            std::lock_guard<std::mutex> l(mLock);
            mExit = true;
            mRequest.reset();
            if (mStream != nullptr) compress_stop(mStream);
        }
        mChanged.notify_all();
        mThread.join();
        std::lock_guard<std::mutex> l(mLock);
        mExit = false;
    }
    if (mModel.empty()) return;
    // The codec may power down again
    CardMixer mixer;
    mixer.setValue("DSP1 Preload Switch", 0);
    mLoaded = false;
    mModel.clear();
}

// The kernel loads the firmware as it is preloaded, and adds its controls to
// the sound card
bool HotwordDsp::loadFirmware() {
    mLoaded = false;
    {
        CardMixer mixer;
        mixer.setValue("DSP1 Preload Switch", 0);
        if (!mixer.setEnum("DSP1 Firmware", "Voice Ctrl") ||
            !mixer.setValue("DSP1 Preload Switch", 1)) {
            return false;
        }
    }
    CardMixer mixer;
    if (!mixer.has(kModelData)) {
        LOG(ERROR) << "the microphones' codec has no firmware (cirrus/cs48l32-dsp1-ctrl.wmfw and "
                      ".bin, from extract-files.sh)";
        return false;
    }
    routeMicsToDsp(mixer);
    mLoaded = mixer.setWord(kMicCountControl, 1) &&
              mixer.setBytes(kModelData, mModel.data(), mModel.size());
    return mLoaded;
}

bool HotwordDsp::listen(bool captures, Listener listener) {
    if (!mThread.joinable()) return false;
    std::lock_guard<std::mutex> l(mLock);
    mRequest = Request{.captures = captures, .listener = std::move(listener)};
    mStart = Start::PENDING;
    mChanged.notify_all();
    if (mCaptures) return true;  // once the stream has read the last hotword
    while (mStart == Start::PENDING) mChanged.wait(mLock);
    if (mStart == Start::OK) return true;
    mRequest.reset();
    return false;
}

void HotwordDsp::stopListening() {
    std::lock_guard<std::mutex> l(mLock);
    mRequest.reset();
    // Wakes the thread, unless a stream reads the last hotword
    if (mStream != nullptr && !mCaptures) {
        mStopped = true;
        compress_stop(mStream);
    }
    mChanged.notify_all();
}

void HotwordDsp::loop() {
    std::lock_guard<std::mutex> l(mLock);
    while (!mExit) {
        if (!mRequest.has_value()) {
            mChanged.wait(mLock);
            continue;
        }

        mLock.unlock();
        // The firmware is gone with the sound card, if that was made anew
        const bool started = (mLoaded && startStream()) || (loadFirmware() && startStream());
        mLock.lock();
        mStart = started ? Start::OK : Start::FAILED;
        mChanged.notify_all();
        if (!started) {
            mLoaded = false;
            mChanged.wait_for(mLock, kRetryInterval);
            continue;
        }

        std::optional<Detection> detection;
        if (mRequest.has_value()) {
            struct compress* const stream = mStream;
            mLock.unlock();
            detection = waitForDetection(stream);
            mLock.lock();
        }
        if (detection.has_value() && mRequest.has_value() && !mStopped) {
            const Request request = *std::exchange(mRequest, std::nullopt);
            mCaptures = request.captures;
            mLock.unlock();
            request.listener(*detection);
            mLock.lock();
            waitForReader();
        }
        mLock.unlock();
        stopStream();
        mLock.lock();
    }
}

// Until a stream has read what was heard, or none comes for it
void HotwordDsp::waitForReader() {
    const auto deadline = std::chrono::steady_clock::now() + kReaderTimeout;
    while (mCaptures && !mReads && !mRequest.has_value() && !mExit) {
        if (mChanged.wait_until(mLock, deadline) == std::cv_status::timeout) break;
    }
    while (mCaptures && mReads && !mExit) mChanged.wait(mLock);
    mCaptures = false;
}

struct compress* HotwordDsp::openStream() {
    struct snd_codec codec = {};
    codec.id = SND_AUDIOCODEC_BESPOKE;
    codec.ch_in = 1;
    codec.ch_out = 1;
    codec.sample_rate = kSampleRate;
    codec.format = SNDRV_PCM_FORMAT_S16_LE;
    struct compr_config config = {};
    config.fragment_size = kFragmentSize;
    config.fragments = kFragmentCount;
    config.codec = &codec;

    struct compress* stream = compress_open(kCard, kDevice, COMPRESS_OUT, &config);
    if (is_compress_ready(stream) && compress_start(stream) == 0) return stream;
    LOG(ERROR) << __func__ << ": " << compress_get_error(stream);
    compress_close(stream);
    return nullptr;
}

bool HotwordDsp::startStream() {
    {
        CardMixer mixer;
        mInput->startListening(mixer);
        enableMics(mixer, true);
    }
    struct compress* const stream = openStream();
    if (stream != nullptr) {
        compress_set_max_poll_wait(stream, kReadTimeoutMs);
        std::lock_guard<std::mutex> l(mLock);
        mStream = stream;
        mStopped = false;
    }
    if (stream != nullptr) {
        CardMixer mixer;
        if (command(mixer, kStartEngine)) return true;
    }
    stopStream();
    return false;
}

// The DSP stops with the stream, and the codec powers down
void HotwordDsp::stopStream() {
    {
        std::lock_guard<std::mutex> l(mLock);
        if (mStream != nullptr) {
            CardMixer mixer;
            mixer.setValue(kCommand, kStopEngine);
            mixer.setValue(kCommand, kStopStreaming);
            compress_stop(mStream);  // a stream that still reads gives up
        }
    }
    struct compress* stream;
    {
        std::lock_guard<std::mutex> r(mReadLock);
        std::lock_guard<std::mutex> l(mLock);
        stream = std::exchange(mStream, nullptr);
        mFragmentBegin = mFragmentEnd = 0;
    }
    if (stream != nullptr) compress_close(stream);
    CardMixer mixer;
    enableMics(mixer, false);
    mInput->stopListening();
}

// None if listening was stopped, or the stream failed
std::optional<HotwordDsp::Detection> HotwordDsp::waitForDetection(struct compress* stream) {
    for (;;) {
        if (compress_wait(stream, -1) != 0) {
            std::lock_guard<std::mutex> l(mLock);
            if (!mStopped && !mExit) {
                LOG(WARNING) << __func__ << ": " << compress_get_error(stream);
                mLoaded = false;
            }
            return std::nullopt;
        }
        CardMixer mixer;
        const std::optional<uint32_t> status = mixer.getWord(kStatus);
        if (!status.has_value()) {
            mLoaded = false;
            return std::nullopt;
        }
        if ((*status & kStatusTriggered) == 0) {
            std::this_thread::sleep_for(kSpuriousWait);
            continue;
        }
        const Detection detection = {
                .captureDelayMs = static_cast<int32_t>(mixer.getWord(kCaptureDelay).value_or(0)),
                .capturePreambleMs =
                        static_cast<int32_t>(mixer.getWord(kCapturePreamble).value_or(0)),
                .score =
                        std::clamp(static_cast<int32_t>(mixer.getWord(kScore).value_or(0)), 0, 100),
        };
        command(mixer, kAckTrigger);
        LOG(DEBUG) << __func__ << ": heard, score " << detection.score << ", delay "
                   << detection.captureDelayMs << " ms, preamble " << detection.capturePreambleMs
                   << " ms";
        return detection;
    }
}

bool HotwordDsp::openCapture() {
    std::lock_guard<std::mutex> l(mLock);
    if (!mCaptures || mReads) return false;
    mReads = true;
    mChanged.notify_all();
    return true;
}

size_t HotwordDsp::readCapture(void* buffer, size_t size) {
    std::lock_guard<std::mutex> r(mReadLock);
    struct compress* stream;
    {
        std::lock_guard<std::mutex> l(mLock);
        if (!mReads || !mCaptures || mStream == nullptr) return 0;
        stream = mStream;
    }
    auto* out = static_cast<uint8_t*>(buffer);
    size_t done = 0;
    while (done < size) {
        if (mFragmentBegin == mFragmentEnd) {
            // Whole fragments, as the kernel only gives whole words
            const int read = compress_read(stream, mFragment.data(), mFragment.size());
            if (read <= 0) {
                LOG(WARNING) << __func__ << ": " << compress_get_error(stream);
                break;
            }
            mFragmentBegin = 0;
            mFragmentEnd = static_cast<size_t>(read);
        }
        const size_t count = std::min(size - done, mFragmentEnd - mFragmentBegin);
        std::memcpy(out + done, mFragment.data() + mFragmentBegin, count);
        mFragmentBegin += count;
        done += count;
    }
    return done;
}

void HotwordDsp::closeCapture() {
    std::lock_guard<std::mutex> l(mLock);
    mReads = false;
    mCaptures = false;
    mChanged.notify_all();
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
