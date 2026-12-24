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
 * Music to an external display's speakers, decoded by the ADSP. The sound
 * card's compressed playback device (the ADSP's MultiMedia5 stream) takes
 * MP3 as the file has it, into a buffer of many seconds, and the ADSP
 * decodes it and plays it to its DisplayPort port, as the display's PCM
 * does: the processor sleeps between writes, rather than decoding and
 * mixing every 20 ms. The ADSP sets its volume too, as Android has none to
 * apply to compressed data.
 *
 * Android writes without blocking: a write takes what fits, and a thread
 * here waits for the rest of it to, or for a drain to end, and tells the
 * stream's worker, which tells Android. A track's drain, for the next one
 * to follow without a gap, opens the DSP's stream for it as the current
 * one plays out.
 */

#define LOG_TAG "AHAL_StreamOutDPOffload"

#include "StreamOutDisplayPortOffload.h"

#include <pthread.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <utility>

#include <android-base/logging.h>
#include <sound/compress_params.h>
#include <tinyalsa/mixer.h>
#include <tinycompress/tinycompress.h>

using aidl::android::hardware::audio::common::AudioOffloadMetadata;
using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::media::audio::common::AudioFormatDescription;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::AudioOffloadInfo;

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// The sound card's compressed playback device: the ADSP's MultiMedia5 stream
constexpr unsigned int kCard = 0;
constexpr unsigned int kDevice = 4;
constexpr char kRouteControl[] = "DISPLAY_PORT_RX Audio Mixer MultiMedia5";
constexpr char kVolumeControl[] = "MultiMedia5 Playback Volume";
constexpr int kUnityGain = 0x2000;  // Q13

constexpr char kMp3[] = "audio/mpeg";

bool setControl(const char* name, int value) {
    struct mixer* mixer = mixer_open(kCard);
    if (mixer == nullptr) {
        LOG(ERROR) << __func__ << ": cannot open the mixer";
        return false;
    }
    struct mixer_ctl* ctl = mixer_get_ctl_by_name(mixer, name);
    const bool ok = ctl != nullptr && mixer_ctl_set_value(ctl, 0, value) == 0;
    if (!ok) LOG(ERROR) << __func__ << ": cannot set " << name << " to " << value;
    mixer_close(mixer);
    return ok;
}

}  // namespace

// static
bool StreamOutDisplayPortOffload::isSupported(const AudioFormatDescription& format) {
    return format.type == AudioFormatType::NON_PCM && format.encoding == kMp3;
}

StreamOutDisplayPortOffload::StreamOutDisplayPortOffload(
        StreamContext&& context, const SourceMetadata& sourceMetadata,
        const std::optional<AudioOffloadInfo>& offloadInfo)
    : StreamOut(std::move(context), offloadInfo),
      StreamCommonImpl(&mContextInstance, sourceMetadata),
      StreamOutHwVolumeHelper(&mContextInstance),
      mSampleRate(getContext().getSampleRate()),
      mVolume(kUnityGain) {}

StreamOutDisplayPortOffload::~StreamOutDisplayPortOffload() {
    cleanupWorker();
    stopNotifier();
}

::android::status_t StreamOutDisplayPortOffload::init(DriverCallbackInterface* callback) {
    // The audio policy configuration's formats for the display's offload
    if (!isSupported(getContext().getFormat()) || mSampleRate <= 0 ||
        (mChannelCount != 1 && mChannelCount != 2) || getContext().getFrameSize() == 0) {
        LOG(ERROR) << __func__
                   << ": unsupported configuration: " << getContext().getFormat().toString() << ", "
                   << getContext().getChannelLayout().toString() << ", " << mSampleRate << " Hz";
        return ::android::NO_INIT;
    }
    if (getContext().getAsyncCallback() == nullptr) {
        LOG(ERROR) << __func__ << ": the stream must not block";
        return ::android::NO_INIT;
    }
    {
        std::lock_guard l(mLock);
        mCallback = callback;
        mExit = false;
    }
    mNotifier = std::thread(&StreamOutDisplayPortOffload::notifierLoop, this);
    return ::android::OK;
}

::android::status_t StreamOutDisplayPortOffload::drain(StreamDescriptor::DrainMode mode) {
    // With nothing played since the device started, there is nothing to
    // wait for: the notifier only tells the worker
    post(mode == StreamDescriptor::DrainMode::DRAIN_EARLY_NOTIFY ? Wait::EARLY_DRAIN : Wait::DRAIN,
         mStarted ? mCompress : nullptr);
    return ::android::OK;
}

// From a pause: the data written goes, with the device
::android::status_t StreamOutDisplayPortOffload::flush() {
    cancel();
    closeDevice();
    mPaused = false;
    return ::android::OK;
}

::android::status_t StreamOutDisplayPortOffload::pause() {
    if (!mPaused) {
        mPaused = true;
        if (mStarted && compress_pause(mCompress) != 0) {
            LOG(WARNING) << __func__ << ": " << compress_get_error(mCompress);
        }
    }
    return ::android::OK;
}

::android::status_t StreamOutDisplayPortOffload::standby() {
    cancel();
    closeDevice();
    return ::android::OK;
}

::android::status_t StreamOutDisplayPortOffload::start() {
    if (!mPaused) {
        return ::android::OK;  // the device opens on the first write
    }
    mPaused = false;
    if (mStarted) {
        if (compress_resume(mCompress) != 0) {
            LOG(WARNING) << __func__ << ": " << compress_get_error(mCompress);
        }
    } else if (mWritten && !startDevice()) {
        return ::android::INVALID_OPERATION;
    }
    // The worker ignores the room found while it was paused: wait again
    if (mSpaceWanted && mStarted) post(Wait::SPACE, mCompress);
    return ::android::OK;
}

::android::status_t StreamOutDisplayPortOffload::transfer(void* buffer, size_t frameCount,
                                                          size_t* actualFrameCount,
                                                          int32_t* /*latencyMs*/) {
    *actualFrameCount = 0;
    mSpaceWanted = false;

    Drained drained;
    {
        std::lock_guard l(mLock);
        if (mRunning == Wait::DRAIN || mRunning == Wait::EARLY_DRAIN) {
            // The device takes no data as it drains: the drain's end tells
            // the worker, and Android writes again
            return ::android::OK;
        }
        drained = std::exchange(mDrained, Drained::NONE);
    }
    if (drained == Drained::STREAM) {
        cancel();
        closeDevice();
    } else if (drained == Drained::TRACK) {
        mStarted = false;
        mWritten = false;
    }
    if (mCompress == nullptr) {
        if (::android::status_t status = openDevice(); status != ::android::OK) return status;
    }

    const size_t frameSize = getContext().getFrameSize();
    const int written =
            compress_write(mCompress, buffer, static_cast<unsigned int>(frameCount * frameSize));
    if (written < 0) {
        LOG(ERROR) << __func__ << ": " << compress_get_error(mCompress);
        return ::android::INVALID_OPERATION;
    }
    *actualFrameCount = static_cast<size_t>(written) / frameSize;
    if (written > 0) mWritten = true;
    if (!mStarted && mWritten && !mPaused && !startDevice()) {
        return ::android::INVALID_OPERATION;
    }
    if (*actualFrameCount < frameCount) {
        // Room comes as the device plays: once it starts, if paused
        mSpaceWanted = true;
        if (mStarted) post(Wait::SPACE, mCompress);
    }
    return ::android::OK;
}

// The frames played, from the DSP's session time, rather than the bytes
// written that the worker counts
::android::status_t StreamOutDisplayPortOffload::refinePosition(
        StreamDescriptor::Position* position) {
    if (mCompress != nullptr && mStarted) {
        unsigned long samples = 0;
        unsigned int rate = 0;
        // Zero while the DSP's stream isn't running: keep what it played
        if (compress_get_tstamp(mCompress, &samples, &rate) == 0) {
            mFramesPlayed = std::max(mFramesPlayed, static_cast<int64_t>(samples));
        }
    }
    position->frames = mFramesBase + mFramesPlayed;
    return ::android::OK;
}

void StreamOutDisplayPortOffload::shutdown() {
    cancel();
    closeDevice();
    stopNotifier();
}

ndk::ScopedAStatus StreamOutDisplayPortOffload::setHwVolume(
        const std::vector<float>& in_channelVolumes) {
    if (auto status = setHwVolumeImpl(in_channelVolumes); !status.isOk()) {
        return status;
    }
    // One gain for the stream: the loudest channel's
    const float volume = *std::max_element(in_channelVolumes.begin(), in_channelVolumes.end());
    const int gain = static_cast<int>(std::lround(volume * kUnityGain));
    mVolume = gain;
    setControl(kVolumeControl, gain);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus StreamOutDisplayPortOffload::updateOffloadMetadata(
        const AudioOffloadMetadata& in_offloadMetadata) {
    if (auto status = StreamOut::updateOffloadMetadata(in_offloadMetadata); !status.isOk()) {
        return status;
    }
    std::lock_guard l(mLock);
    mDelayFrames = static_cast<uint32_t>(in_offloadMetadata.delayFrames);
    mPaddingFrames = static_cast<uint32_t>(in_offloadMetadata.paddingFrames);
    return ndk::ScopedAStatus::ok();
}

::android::status_t StreamOutDisplayPortOffload::openDevice() {
    struct snd_codec codec = {};
    codec.id = SND_AUDIOCODEC_MP3;
    codec.ch_in = static_cast<__u32>(mChannelCount);
    codec.ch_out = codec.ch_in;
    codec.sample_rate = static_cast<__u32>(mSampleRate);
    if (mOffloadInfo.has_value() && mOffloadInfo->bitRatePerSecond > 0) {
        codec.bit_rate = static_cast<__u32>(mOffloadInfo->bitRatePerSecond);
    }
    struct compr_config config = {
            .fragment_size = kFragmentSize,
            .fragments = kFragments,
            .codec = &codec,
    };

    // The device takes the volume, and the route, as it opens
    setControl(kVolumeControl, mVolume);
    setControl(kRouteControl, 1);
    mCompress = compress_open(kCard, kDevice, COMPRESS_IN, &config);
    if (!is_compress_ready(mCompress)) {
        LOG(ERROR) << __func__ << ": cannot open the display's compressed playback (card " << kCard
                   << ", device " << kDevice << "): " << compress_get_error(mCompress);
        compress_close(mCompress);
        mCompress = nullptr;
        setControl(kRouteControl, 0);
        return ::android::NO_INIT;
    }
    compress_nonblock(mCompress, 1);

    // The first track's encoder delay, dropped as it starts
    struct compr_gapless_mdata gapless = {};
    {
        std::lock_guard l(mLock);
        gapless.encoder_delay = mDelayFrames;
        gapless.encoder_padding = mPaddingFrames;
    }
    if (compress_set_gapless_metadata(mCompress, &gapless) != 0) {
        LOG(WARNING) << __func__ << ": " << compress_get_error(mCompress);
    }
    mStarted = false;
    mWritten = false;
    mFramesPlayed = 0;
    return ::android::OK;
}

// With the notifier idle
void StreamOutDisplayPortOffload::closeDevice() {
    if (mCompress != nullptr) {
        compress_close(mCompress);
        mCompress = nullptr;
        setControl(kRouteControl, 0);
    }
    mFramesBase += mFramesPlayed;
    mFramesPlayed = 0;
    mStarted = false;
    mWritten = false;
    mSpaceWanted = false;
    std::lock_guard l(mLock);
    mDrained = Drained::NONE;
}

bool StreamOutDisplayPortOffload::startDevice() {
    if (compress_start(mCompress) != 0) {
        LOG(ERROR) << __func__ << ": " << compress_get_error(mCompress);
        return false;
    }
    mStarted = true;
    return true;
}

void StreamOutDisplayPortOffload::post(Wait wait, struct compress* compress) {
    std::lock_guard l(mLock);
    mPending = {.wait = wait, .compress = compress};
    mCv.notify_all();
}

// Ends the notifier's wait, without telling the worker, and waits for it
void StreamOutDisplayPortOffload::cancel() {
    std::lock_guard l(mLock);
    ++mGeneration;
    mPending = {};
    if (mRunning != Wait::NONE && mCompress != nullptr) {
        // Wakes a drain, or a wait for room: the device is closed next
        compress_stop(mCompress);
    }
    while (mRunning != Wait::NONE) mCv.wait(mLock);
}

void StreamOutDisplayPortOffload::stopNotifier() {
    {
        std::lock_guard l(mLock);
        mExit = true;
        mCv.notify_all();
    }
    if (mNotifier.joinable()) mNotifier.join();
}

void StreamOutDisplayPortOffload::notifierLoop() {
    pthread_setname_np(pthread_self(), "dp_offload");
    mLock.lock();
    while (true) {
        while (!mExit && mPending.wait == Wait::NONE) mCv.wait(mLock);
        if (mExit) break;
        const Request request = std::exchange(mPending, {});
        const uint64_t generation = mGeneration;
        mRunning = request.wait;

        Drained drained = Drained::NONE;
        mLock.unlock();
        if (request.wait == Wait::SPACE) {
            waitForSpace(request.compress);
        } else {
            drained = drainDevice(request);
        }
        mLock.lock();

        // Not once cancelled: the worker has moved on. The callbacks don't
        // block: the worker runs them after its command, if it has one.
        if (generation == mGeneration) {
            switch (request.wait) {
                case Wait::SPACE:
                    mCallback->onBufferStateChange(0);
                    break;
                case Wait::DRAIN:
                    mDrained = drained;
                    mCallback->onClipStateChange(0, false);
                    break;
                case Wait::EARLY_DRAIN:
                    // Ready for the next track's data, then the end of
                    // this one's, which the drain has already reached
                    mDrained = drained;
                    mCallback->onClipStateChange(1, false);
                    mCallback->onClipStateChange(0, false);
                    break;
                case Wait::NONE:
                    break;
            }
        }
        mRunning = Wait::NONE;
        mCv.notify_all();
    }
    mLock.unlock();
}

// Until the device has room, on a started device: woken by the DSP as it
// takes data, without waking the processor in between, or by the stop of
// the device as the worker cancels the wait
void StreamOutDisplayPortOffload::waitForSpace(struct compress* compress) {
    if (compress_wait(compress, -1) != 0) {
        // Stopped, or the worker's next write finds what is wrong
        LOG(DEBUG) << __func__ << ": " << compress_get_error(compress);
    }
}

StreamOutDisplayPortOffload::Drained StreamOutDisplayPortOffload::drainDevice(
        const Request& request) {
    struct compress* compress = request.compress;
    if (compress == nullptr) return Drained::NONE;

    if (request.wait == Wait::EARLY_DRAIN) {
        // The DSP's stream for the next track opens with the encoder delay
        // set after it is signalled, and this track's padding is dropped as
        // it ends. Android gives the next track's only as it writes it, so
        // this one's stands for it.
        struct compr_gapless_mdata gapless = {};
        {
            std::lock_guard l(mLock);
            gapless.encoder_delay = mDelayFrames;
            gapless.encoder_padding = mPaddingFrames;
        }
        if (compress_set_gapless_metadata(compress, &gapless) == 0 &&
            compress_next_track(compress) == 0 &&
            compress_set_gapless_metadata(compress, &gapless) == 0 &&
            compress_partial_drain(compress) == 0) {
            return Drained::TRACK;
        }
        LOG(WARNING) << __func__ << ": no gapless drain: " << compress_get_error(compress);
    }
    if (compress_drain(compress) != 0) {
        LOG(WARNING) << __func__ << ": " << compress_get_error(compress);
    }
    return Drained::STREAM;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
