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
 * volume: the display sets the loudness.
 */

#define LOG_TAG "AHAL_StreamOutDisplayPort"

#include "StreamOutDisplayPort.h"

#include <algorithm>
#include <utility>

#include <android-base/logging.h>
#include <audio_utils/clock.h>
#include <tinyalsa/mixer.h>
#include <tinyalsa/pcm.h>
#include <unistd.h>

#include "SoundCard.h"

using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::media::audio::common::AudioChannelLayout;
using aidl::android::media::audio::common::AudioFormatDescription;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::AudioOffloadInfo;
using aidl::android::media::audio::common::PcmType;

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// The sound card's third PCM: the ADSP's MultiMedia3 stream
constexpr unsigned int kCard = 0;
constexpr unsigned int kDevice = 2;
constexpr char kRouteControl[] = "DISPLAY_PORT_RX Audio Mixer MultiMedia3";
constexpr unsigned int kChannels = 2;

bool setRoute(bool on) {
    struct mixer* mixer = mixer_open(kCard);
    if (mixer == nullptr) {
        LOG(ERROR) << __func__ << ": cannot open the mixer";
        return false;
    }
    struct mixer_ctl* ctl = mixer_get_ctl_by_name(mixer, kRouteControl);
    const bool ok = ctl != nullptr && mixer_ctl_set_value(ctl, 0, on ? 1 : 0) == 0;
    if (!ok) LOG(ERROR) << __func__ << ": cannot set " << kRouteControl;
    mixer_close(mixer);
    return ok;
}

}  // namespace

StreamOutDisplayPort::StreamOutDisplayPort(StreamContext&& context,
                                           const SourceMetadata& sourceMetadata,
                                           const std::optional<AudioOffloadInfo>& offloadInfo,
                                           std::shared_ptr<EchoReference> echo)
    : StreamOut(std::move(context), offloadInfo),
      StreamCommonImpl(&mContextInstance, sourceMetadata),
      mSampleRate(getContext().getSampleRate()),
      mEcho(std::move(echo)) {}

StreamOutDisplayPort::~StreamOutDisplayPort() {
    cleanupWorker();
}

::android::status_t StreamOutDisplayPort::init(DriverCallbackInterface* /*callback*/) {
    // The audio policy configuration's only format for the display
    const bool stereoPcm16 =
            getContext().getFormat() == AudioFormatDescription{.type = AudioFormatType::PCM,
                                                               .pcm = PcmType::INT_16_BIT} &&
            getContext().getChannelLayout() ==
                    AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                            AudioChannelLayout::LAYOUT_STEREO);
    if (!stereoPcm16 || mSampleRate <= 0) {
        LOG(ERROR) << __func__
                   << ": unsupported configuration: " << getContext().getFormat().toString() << ", "
                   << getContext().getChannelLayout().toString() << ", " << mSampleRate << " Hz";
        return ::android::NO_INIT;
    }
    return ::android::OK;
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
    config.channels = kChannels;
    config.rate = mSampleRate;
    config.format = PCM_FORMAT_S16_LE;
    config.period_size = kPeriodFrames;
    config.period_count = kPeriodCount;
    config.start_threshold = kPeriodFrames * kPeriodCount / 2;
    config.stop_threshold = stopThreshold(kPeriodFrames, kPeriodCount);

    setRoute(true);
    mPcm = pcm_open(kCard, kDevice, PCM_OUT | PCM_MONOTONIC, &config);
    // The DisplayPort link may be down: that shows when the ADSP's port starts, in prepare
    if (!pcm_is_ready(mPcm) || pcm_prepare(mPcm) != 0) {
        LOG(ERROR) << __func__ << ": cannot start the display's audio (card " << kCard
                   << ", device " << kDevice << "): " << pcm_get_error(mPcm);
        pcm_close(mPcm);
        mPcm = nullptr;
        setRoute(false);
        mRetry.schedule();
    }
}

::android::status_t StreamOutDisplayPort::transfer(void* buffer, size_t frameCount,
                                                   size_t* actualFrameCount, int32_t* latencyMs) {
    if (!mStarted) {
        LOG(ERROR) << __func__ << ": the stream is not started";
        return ::android::NO_INIT;
    }
    *actualFrameCount = frameCount;
    if (mPcm == nullptr && mRetry.isDue()) openPcm();
    // tinyalsa recovers from underruns itself: the sound card is gone
    if (mPcm != nullptr && pcm_writei(mPcm, buffer, static_cast<unsigned int>(frameCount)) < 0) {
        LOG(WARNING) << __func__ << ": write failed: " << pcm_get_error(mPcm);
        closePcm();
        mRetry.schedule();
    }
    if (mPcm == nullptr) {
        usleep(static_cast<useconds_t>(frameCount * MICROS_PER_SECOND / mSampleRate));
        *latencyMs = StreamDescriptor::LATENCY_UNKNOWN;
        return ::android::OK;
    }
    if (mEcho.isNeeded()) tellEchoCanceller(static_cast<const int16_t*>(buffer), frameCount);
    *latencyMs = static_cast<int32_t>(pcm_get_buffer_size(mPcm) * MILLIS_PER_SECOND / mSampleRate);
    return ::android::OK;
}

// The frames that were just written
void StreamOutDisplayPort::tellEchoCanceller(const int16_t* frames, size_t frameCount) {
    static_assert(kChannels == EchoReference::kChannels);
    const std::optional<int64_t> played = playbackTimeNs(mPcm, frameCount, mSampleRate);
    if (!played.has_value()) return;
    mEchoFrames.resize(frameCount * kChannels);
    std::transform(frames, frames + mEchoFrames.size(), mEchoFrames.begin(),
                   [](int16_t sample) { return static_cast<float>(sample) / 32768; });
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
    if (mPcm != nullptr) {
        pcm_close(mPcm);
        mPcm = nullptr;
        setRoute(false);
    }
}

void StreamOutDisplayPort::shutdown() {
    closePcm();
    mStarted = false;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
