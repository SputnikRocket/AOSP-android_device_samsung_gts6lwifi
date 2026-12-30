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
 * An external display's speakers, over DisplayPort on the USB-C port. The
 * sound card's third PCM (the ADSP's MultiMedia3 stream) plays them, routed
 * to the ADSP's DisplayPort port, which the DisplayPort controller sends to
 * the display. Android connects them as its HDMI output while the display has
 * audio, from the DisplayPort controller's jack (the framework overlay's
 * config_useDevInputEventForAudioJack), and plays them stereo, at its own
 * volume: the display sets the loudness. An app's sound in another format of
 * the display's goes to it unmixed, from the sound card's last PCM (the ADSP's
 * MultiMedia8 stream).
 */

#define LOG_TAG "AHAL_StreamOutDisplayPort"

#include "StreamOutDisplayPort.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

#include <android-base/logging.h>
#include <audio_utils/clock.h>
#include <tinyalsa/pcm.h>
#include <unistd.h>

#include "CardMixer.h"
#include "ChannelBed.h"
#include "DisplayFormats.h"

using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::media::audio::common::AudioChannelLayout;
using aidl::android::media::audio::common::AudioFormatDescription;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::AudioOffloadInfo;
using aidl::android::media::audio::common::PcmType;

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

constexpr unsigned int kCard = 0;

// How long the mixer's output gets to close its PCM: it looks at each period
constexpr std::chrono::milliseconds kMixerCloseTime{200};

bool setRoute(const char* control, bool on) {
    return CardMixer().setValue(control, on ? 1 : 0);
}

size_t channelCount(const AudioChannelLayout& layout) {
    if (layout.getTag() != AudioChannelLayout::Tag::layoutMask) return 0;
    switch (layout.get<AudioChannelLayout::Tag::layoutMask>()) {
        case AudioChannelLayout::LAYOUT_STEREO:
            return 2;
        case AudioChannelLayout::LAYOUT_5POINT1:
        case AudioChannelLayout::LAYOUT_5POINT1_SIDE:
            return 6;
        case AudioChannelLayout::LAYOUT_7POINT1:
            return 8;
        default:
            return 0;
    }
}

}  // namespace

bool DisplayPortOwner::isTaken() const {
    std::lock_guard l(mLock);
    return mTaken;
}

void DisplayPortOwner::setMixerOpen(bool open) {
    {
        std::lock_guard l(mLock);
        mMixerOpen = open;
    }
    mMixerClosed.notify_all();
}

void DisplayPortOwner::take() {
    std::unique_lock l(mLock);
    ::android::base::ScopedLockAssertion lock_assertion(mLock);
    mTaken = true;
    const auto end = std::chrono::steady_clock::now() + kMixerCloseTime;
    while (mMixerOpen) {
        if (mMixerClosed.wait_until(l, end) == std::cv_status::timeout) {
            LOG(WARNING) << __func__ << ": the mixer's output goes on: the ADSP converts";
            return;
        }
    }
}

void DisplayPortOwner::giveBack() {
    std::lock_guard l(mLock);
    mTaken = false;
}

// The sound card's third PCM: the ADSP's MultiMedia3 stream
const StreamOutDisplayPort::Pcm StreamOutDisplayPort::kMixerPcm = {
        .device = 2,
        .routeControl = "DISPLAY_PORT_RX Audio Mixer MultiMedia3",
};
// Its last: the ADSP's MultiMedia8 stream
const StreamOutDisplayPort::Pcm StreamOutDisplayPort::kDirectPcm = {
        .device = SharedPcm::kDevice,
        .routeControl = "DISPLAY_PORT_RX Audio Mixer MultiMedia8",
};

StreamOutDisplayPort::StreamOutDisplayPort(StreamContext&& context,
                                           const SourceMetadata& sourceMetadata,
                                           const std::optional<AudioOffloadInfo>& offloadInfo,
                                           bool direct, std::shared_ptr<DisplayPortOwner> owner,
                                           std::shared_ptr<SharedPcm> sharedPcm,
                                           std::shared_ptr<EchoReference> echo)
    : StreamOut(std::move(context), offloadInfo),
      StreamCommonImpl(&mContextInstance, sourceMetadata),
      StreamOutHwVolumeHelper(&mContextInstance),
      mDirect(direct),
      mPcmDevice(direct ? kDirectPcm : kMixerPcm),
      mOwner(std::move(owner)),
      mSharedPcm(std::move(sharedPcm)),
      mSampleRate(getContext().getSampleRate()),
      mChannels(channelCount(getContext().getChannelLayout())),
      m16Bit(getContext().getFormat().pcm == PcmType::INT_16_BIT),
      mIsFloat(getContext().getFormat().pcm == PcmType::FLOAT_32_BIT),
      mPeriodFrames(periodFramesAt(mSampleRate)),
      // Silent until AudioFlinger sets the volume, which it does first
      mChannelVolumes(mChannels, 0.0f),
      mEcho(std::move(echo)) {}

StreamOutDisplayPort::~StreamOutDisplayPort() {
    cleanupWorker();
}

// The audio policy configuration's format for Android's mixer, or for an app's
// own sound, those of the display that PrimaryModule gives Android
bool StreamOutDisplayPort::isSupported() const {
    const AudioFormatDescription& format = getContext().getFormat();
    if (format.type != AudioFormatType::PCM || mSampleRate <= 0) return false;
    if (!mDirect) return m16Bit && mChannels == 2;
    return mChannels != 0 && (m16Bit || format.pcm == PcmType::INT_24_BIT || mIsFloat);
}

::android::status_t StreamOutDisplayPort::init(DriverCallbackInterface* /*callback*/) {
    if (!isSupported()) {
        LOG(ERROR) << __func__
                   << ": unsupported configuration: " << getContext().getFormat().toString() << ", "
                   << getContext().getChannelLayout().toString() << ", " << mSampleRate << " Hz";
        return ::android::NO_INIT;
    }
    if (mDirect) {
        // Without its PCM (an older kernel), Android falls back to its mixer
        const std::string node = "/dev/snd/pcmC" + std::to_string(kCard) + "D" +
                                 std::to_string(mPcmDevice.device) + "p";
        if (access(node.c_str(), W_OK) != 0) {
            PLOG(ERROR) << __func__ << ": no direct output: " << node;
            return ::android::NO_INIT;
        }
    }
    return ::android::OK;
}

ndk::ScopedAStatus StreamOutDisplayPort::getHwVolume(std::vector<float>* _aidl_return) {
    return mDirect ? getHwVolumeImpl(_aidl_return) : StreamOut::getHwVolume(_aidl_return);
}

ndk::ScopedAStatus StreamOutDisplayPort::setHwVolume(const std::vector<float>& in_channelVolumes) {
    if (!mDirect) return StreamOut::setHwVolume(in_channelVolumes);
    ndk::ScopedAStatus status = setHwVolumeImpl(in_channelVolumes);
    if (status.isOk()) {
        std::lock_guard guard(mVolumeLock);
        mChannelVolumes = in_channelVolumes;
    }
    return status;
}

::android::status_t StreamOutDisplayPort::drain(StreamDescriptor::DrainMode) {
    if (mPcm != nullptr) {
        usleep(static_cast<useconds_t>(pcm_get_buffer_size(mPcm) * MICROS_PER_SECOND /
                                       mSampleRate));
    }
    return ::android::OK;
}

::android::status_t StreamOutDisplayPort::flush() {
    return ::android::OK;
}

::android::status_t StreamOutDisplayPort::pause() {
    return ::android::OK;
}

::android::status_t StreamOutDisplayPort::standby() {
    shutdown();
    return ::android::OK;
}

::android::status_t StreamOutDisplayPort::start() {
    if (mStarted) {
        return ::android::OK;  // resuming after a pause
    }
    mStarted = true;
    openPcm();
    return ::android::OK;
}

// Without the PCM, Android's playback goes on, and the log says why there is
// no sound
void StreamOutDisplayPort::openPcm() {
    struct pcm_config config = {};
    config.channels = static_cast<unsigned int>(mChannels);
    config.rate = static_cast<unsigned int>(mSampleRate);
    config.format = m16Bit ? PCM_FORMAT_S16_LE : PCM_FORMAT_S32_LE;
    config.period_size = mPeriodFrames;
    config.period_count = kPeriodCount;
    config.start_threshold = mPeriodFrames * kPeriodCount / 2;
    config.stop_threshold = stopThreshold(mPeriodFrames, kPeriodCount);

    if (mDirect) {
        if (!mSharedPcm->acquire()) {
            LOG(WARNING) << __func__ << ": a recording in high resolution has the PCM";
            mRetry.schedule();
            return;
        }
        mOwner->take();
    } else {
        // Known to be open before it is, for take() to wait
        mOwner->setMixerOpen(true);
        if (mOwner->isTaken()) {
            mOwner->setMixerOpen(false);
            return;
        }
    }
    setRoute(mPcmDevice.routeControl, true);
    mPcm = pcm_open(kCard, mPcmDevice.device, PCM_OUT | PCM_MONOTONIC, &config);
    // The DisplayPort link may be down: that shows when the ADSP's port starts, in prepare
    if (!pcm_is_ready(mPcm) || pcm_prepare(mPcm) != 0) {
        LOG(ERROR) << __func__ << ": cannot start the display's audio (card " << kCard
                   << ", device " << mPcmDevice.device << "): " << pcm_get_error(mPcm);
        closePcm();
        mRetry.schedule();
    }
    if (mDirect) mOwner->giveBack();
}

::android::status_t StreamOutDisplayPort::transfer(void* buffer, size_t frameCount,
                                                   size_t* actualFrameCount, int32_t* latencyMs) {
    if (!mStarted) {
        LOG(ERROR) << __func__ << ": the stream is not started";
        return ::android::NO_INIT;
    }
    *actualFrameCount = frameCount;
    if (!mDirect && mPcm != nullptr && mOwner->isTaken()) closePcm();
    if (mPcm == nullptr && mRetry.isDue()) openPcm();
    const void* frames = buffer;
    if (mPcm != nullptr) {
        if (mDirect) frames = toDisplay(buffer, frameCount);
        // tinyalsa recovers from underruns itself: the sound card is gone
        if (pcm_writei(mPcm, frames, static_cast<unsigned int>(frameCount)) < 0) {
            LOG(WARNING) << __func__ << ": write failed: " << pcm_get_error(mPcm);
            closePcm();
            mRetry.schedule();
        }
    }
    if (mPcm == nullptr) {
        usleep(static_cast<useconds_t>(frameCount * MICROS_PER_SECOND / mSampleRate));
        *latencyMs = StreamDescriptor::LATENCY_UNKNOWN;
        return ::android::OK;
    }
    if (mSampleRate == EchoReference::kSampleRate && mEcho.isNeeded()) {
        tellEchoCanceller(frames, frameCount);
    }
    *latencyMs = static_cast<int32_t>(pcm_get_buffer_size(mPcm) * MILLIS_PER_SECOND / mSampleRate);
    return ::android::OK;
}

// An app's own sound, for the sound card: with the ADSP's order of the
// channels, and the volume. At full volume, no bit of a sample changes.
const void* StreamOutDisplayPort::toDisplay(const void* buffer, size_t frameCount) {
    const size_t count = frameCount * mChannels;
    if (mFrames.size() < count) {
        mSamples.resize(count);
        mOrdered.resize(count);
        mFrames.resize(count);
    }
    const float* samples = mSamples.data();
    if (mIsFloat) {
        samples = static_cast<const float*>(buffer);
    } else if (m16Bit) {
        toFloat(static_cast<const int16_t*>(buffer), mSamples.data(), count);
    } else {
        toFloat24(static_cast<const uint8_t*>(buffer), mSamples.data(), count);
    }
    const size_t* const order = displayChannelOrder(static_cast<int>(mChannels));
    {
        std::lock_guard guard(mVolumeLock);
        for (size_t channel = 0; channel < mChannels; channel++) {
            const size_t from = order[channel];
            const float volume = mChannelVolumes[from];
            for (size_t frame = 0; frame < frameCount; frame++) {
                mOrdered[frame * mChannels + channel] = volume * samples[frame * mChannels + from];
            }
        }
    }
    if (m16Bit) {
        toInt16(mOrdered.data(), reinterpret_cast<int16_t*>(mFrames.data()), count);
    } else {
        toInt32(mOrdered.data(), mFrames.data(), count);
    }
    return mFrames.data();
}

// The frames that were just written, as stereo: in the ADSP's order, the
// subwoofer and the center, third and fourth, are for both sides, and the
// others are in pairs
void StreamOutDisplayPort::tellEchoCanceller(const void* frames, size_t frameCount) {
    static_assert(EchoReference::kChannels == 2);
    const std::optional<int64_t> played = playbackTimeNs(mPcm, frameCount, mSampleRate);
    if (!played.has_value()) return;
    const float* samples = mOrdered.data();
    if (!mDirect) {
        mSamples.resize(frameCount * mChannels);
        toFloat(static_cast<const int16_t*>(frames), mSamples.data(), mSamples.size());
        samples = mSamples.data();
    }
    mEchoFrames.assign(frameCount * 2, 0.0f);
    for (size_t frame = 0; frame < frameCount; frame++) {
        for (size_t channel = 0; channel < mChannels; channel++) {
            const float sample = samples[frame * mChannels + channel];
            if (channel == 2 || channel == 3) {
                mEchoFrames[frame * 2] += 0.5f * sample;
                mEchoFrames[frame * 2 + 1] += 0.5f * sample;
            } else {
                mEchoFrames[frame * 2 + channel % 2] += sample;
            }
        }
    }
    mEcho.write(mEchoFrames.data(), frameCount, *played);
}

// The position counts the frames written: take off those not played yet
::android::status_t StreamOutDisplayPort::refinePosition(StreamDescriptor::Position* position) {
    if (mPcm == nullptr) {
        return ::android::OK;
    }
    unsigned int avail;
    struct timespec timestamp;
    if (pcm_get_htimestamp(mPcm, &avail, &timestamp) != 0) {
        return ::android::OK;  // not running yet
    }
    const int64_t queued = static_cast<int64_t>(pcm_get_buffer_size(mPcm)) - avail;
    position->frames = std::max<int64_t>(position->frames - queued, 0);
    position->timeNs = audio_utils_ns_from_timespec(&timestamp);
    return ::android::OK;
}

void StreamOutDisplayPort::closePcm() {
    if (mPcm == nullptr) return;
    pcm_close(mPcm);
    mPcm = nullptr;
    setRoute(mPcmDevice.routeControl, false);
    if (mDirect) {
        mSharedPcm->release();
    } else {
        mOwner->setMixerOpen(false);
    }
}

void StreamOutDisplayPort::shutdown() {
    closePcm();
    mStarted = false;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
