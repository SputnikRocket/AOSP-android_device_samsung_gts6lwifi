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
 * The four speakers, as one stream. The sound card (one of the ADSP's playback
 * streams, routed to the secondary TDM interface: SoundCard.h) has a channel
 * for each: each amplifier plays one TDM slot, in the order of the device
 * tree's sound card (FL, FR, RL, RR). Android plays stereo: this applies the
 * surround sound to media, if the user turned it on (SurroundSound.cpp), maps
 * the sound onto the speakers by the screen's rotation (SpeakerRouting.cpp),
 * then applies the speakers' tuning for the volume (SpeakerDsp.cpp).
 */

#define LOG_TAG "AHAL_StreamOutSpeakers"

#include "StreamOutSpeakers.h"

#include <algorithm>
#include <ctime>

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <audio_utils/clock.h>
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

// Set to false to play without the speakers' tuning, from the next start:
// for comparison
constexpr char kTuningProperty[] = "vendor.audio.speaker_tuning";

constexpr unsigned int kCard = 0;

Rotation toRotation(ScreenRotation rotation) {
    switch (rotation) {
        case ScreenRotation::DEG_90:
            return Rotation::kDeg90;
        case ScreenRotation::DEG_180:
            return Rotation::kDeg180;
        case ScreenRotation::DEG_270:
            return Rotation::kDeg270;
        case ScreenRotation::DEG_0:
        default:
            return Rotation::kDeg0;
    }
}

bool isStereoPcm16(const StreamContext& context) {
    return context.getFormat() == AudioFormatDescription{.type = AudioFormatType::PCM,
                                                         .pcm = PcmType::INT_16_BIT} &&
           context.getChannelLayout() == AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                                                 AudioChannelLayout::LAYOUT_STEREO);
}

}  // namespace

StreamOutSpeakers::StreamOutSpeakers(StreamContext&& context, const SourceMetadata& sourceMetadata,
                                     const std::optional<AudioOffloadInfo>& offloadInfo,
                                     const SpeakerPcm& pcm,
                                     std::shared_ptr<const RotationState> rotation,
                                     std::shared_ptr<SpeakerAmps> amps)
    : StreamOut(std::move(context), offloadInfo),
      StreamCommonImpl(&mContextInstance, sourceMetadata),
      mPcmConfig(pcm),
      mRotation(std::move(rotation)),
      mAmps(std::move(amps)),
      mSampleRate(getContext().getSampleRate()),
      mRouter(currentRouting()) {
    updateVolumeStep(sourceMetadata);
    mSurroundControl.setTracks(sourceMetadata);
}

StreamOutSpeakers::~StreamOutSpeakers() {
    cleanupWorker();
}

::android::status_t StreamOutSpeakers::init(DriverCallbackInterface* /*callback*/) {
    // The audio policy configuration's only format for the speakers
    if (!isStereoPcm16(getContext()) || mSampleRate <= 0) {
        LOG(ERROR) << __func__
                   << ": unsupported configuration: " << getContext().getFormat().toString() << ", "
                   << getContext().getChannelLayout().toString() << ", " << mSampleRate << " Hz";
        return ::android::NO_INIT;
    }
    mBuffer.resize(getContext().getBufferSizeInFrames() * kSpeakerCount);
    mTuner = std::make_unique<SpeakerTuner>(static_cast<float>(mSampleRate));
    if (mPcmConfig.media) {
        mSurround = std::make_unique<SurroundSound>(static_cast<float>(mSampleRate));
    }
    return ::android::OK;
}

// AudioFlinger mixes the tracks at their volumes, and gives them in the
// metadata, with each change: the tuning and the surround sound follow the
// loudest. With no tracks, they keep the last.
ndk::ScopedAStatus StreamOutSpeakers::updateMetadata(const SourceMetadata& sourceMetadata) {
    ndk::ScopedAStatus status = StreamOut::updateMetadata(sourceMetadata);
    if (status.isOk()) {
        updateVolumeStep(sourceMetadata);
        mSurroundControl.setTracks(sourceMetadata);
    }
    return status;
}

void StreamOutSpeakers::updateVolumeStep(const SourceMetadata& sourceMetadata) {
    if (sourceMetadata.tracks.empty()) {
        return;
    }
    float gain = 0;
    for (const auto& track : sourceMetadata.tracks) {
        gain = std::max(gain, track.gain);
    }
    const int step = volumeStepFor(gain);
    if (mVolumeStep.exchange(step, std::memory_order_relaxed) != step) {
        LOG(DEBUG) << __func__ << ": " << step;
    }
}

::android::status_t StreamOutSpeakers::drain(StreamDescriptor::DrainMode) {
    if (mPcm != nullptr) {
        usleep(static_cast<useconds_t>(pcm_get_buffer_size(mPcm) * MICROS_PER_SECOND / mSampleRate));
    }
    return ::android::OK;
}

::android::status_t StreamOutSpeakers::flush() {
    return ::android::OK;
}

::android::status_t StreamOutSpeakers::pause() {
    return ::android::OK;
}

::android::status_t StreamOutSpeakers::standby() {
    closePcm();
    return ::android::OK;
}

::android::status_t StreamOutSpeakers::start() {
    if (mPcm != nullptr || mDiscard) {
        return ::android::OK;  // resuming after a pause
    }

    const bool tuning = ::android::base::GetBoolProperty(kTuningProperty, true);
    if (tuning != mTuningEnabled) {
        LOG(INFO) << __func__ << ": speaker tuning " << (tuning ? "on" : "off");
        mTuningEnabled = tuning;
    }
    if (mSurround != nullptr) {
        // As the user has it now, from the first sound on
        mSurroundControl.apply(*mSurround);
        mSurround->reset();
    }

    struct pcm_config config = {};
    config.channels = kSpeakerCount;
    config.rate = mSampleRate;
    config.format = PCM_FORMAT_S16_LE;
    config.period_size = mPcmConfig.periodFrames;
    config.period_count = mPcmConfig.periodCount;
    config.start_threshold = mPcmConfig.startFrames;
    config.stop_threshold = mPcmConfig.periodFrames * mPcmConfig.periodCount;

    mAmps->route(mPcmConfig.routeControl);
    mPcm = pcm_open(kCard, mPcmConfig.device, PCM_OUT | PCM_MONOTONIC, &config);
    if (!pcm_is_ready(mPcm)) {
        // Keep Android's playback going, and say why there is no sound
        LOG(ERROR) << __func__ << ": cannot open the speakers (card " << kCard << ", device "
                   << mPcmConfig.device << "): " << pcm_get_error(mPcm);
        pcm_close(mPcm);
        mPcm = nullptr;
        mDiscard = true;
        return ::android::OK;
    }
    if (pcm_get_buffer_size(mPcm) != config.stop_threshold) {
        LOG(ERROR) << __func__ << ": the sound card's buffer has " << pcm_get_buffer_size(mPcm)
                   << " frames, not " << config.stop_threshold;
    }

    // Preparing the PCM turns the amplifiers on, and runs their DSPs
    if (pcm_prepare(mPcm) != 0) {
        LOG(WARNING) << __func__ << ": cannot prepare the speakers: " << pcm_get_error(mPcm);
    } else {
        mAmps->calibrate();
    }
    return ::android::OK;
}

void StreamOutSpeakers::applySurround(int16_t* frames, size_t frameCount) {
    if (mSurround == nullptr) {
        return;
    }
    // The natural orientation is the wide one
    const Rotation rotation = toRotation(mRotation->load(std::memory_order_relaxed));
    const bool wide = rotation == Rotation::kDeg0 || rotation == Rotation::kDeg180;
    mSurround->setOutput(wide ? SurroundSound::Output::kSpeakersWide
                              : SurroundSound::Output::kSpeakersNarrow);
    mSurroundControl.apply(*mSurround);
    mSurround->process(frames, frameCount);
}

Routing StreamOutSpeakers::currentRouting() const {
    return routingFor(toRotation(mRotation->load(std::memory_order_relaxed)));
}

::android::status_t StreamOutSpeakers::transfer(void* buffer, size_t frameCount,
                                                size_t* actualFrameCount, int32_t* latencyMs) {
    if (mDiscard) {
        usleep(static_cast<useconds_t>(frameCount * MICROS_PER_SECOND / mSampleRate));
        *actualFrameCount = frameCount;
        *latencyMs = StreamDescriptor::LATENCY_UNKNOWN;
        return ::android::OK;
    }
    if (mPcm == nullptr) {
        LOG(ERROR) << __func__ << ": the stream is not started";
        return ::android::NO_INIT;
    }

    if (mBuffer.size() < frameCount * kSpeakerCount) {
        mBuffer.resize(frameCount * kSpeakerCount);
    }
    applySurround(static_cast<int16_t*>(buffer), frameCount);
    mRouter.route(static_cast<const int16_t*>(buffer), mBuffer.data(), frameCount, currentRouting());
    if (mTuningEnabled) {
        mTuner->process(mBuffer.data(), frameCount, mVolumeStep.load(std::memory_order_relaxed));
    }

    // tinyalsa recovers from underruns itself
    if (pcm_writei(mPcm, mBuffer.data(), static_cast<unsigned int>(frameCount)) < 0) {
        LOG(WARNING) << __func__ << ": write failed: " << pcm_get_error(mPcm);
        return ::android::INVALID_OPERATION;
    }
    *actualFrameCount = frameCount;
    *latencyMs = static_cast<int32_t>((pcm_get_buffer_size(mPcm) + processingLatencyFrames()) *
                                      MILLIS_PER_SECOND / mSampleRate);
    return ::android::OK;
}

// The position counts the frames written: take off those not played yet,
// in the sound card's buffer and in the processing.
::android::status_t StreamOutSpeakers::refinePosition(StreamDescriptor::Position* position) {
    if (mPcm == nullptr) {
        return ::android::OK;
    }
    unsigned int avail;
    struct timespec timestamp;
    if (pcm_get_htimestamp(mPcm, &avail, &timestamp) != 0) {
        return ::android::OK;  // not running yet
    }
    const int64_t queued = static_cast<int64_t>(pcm_get_buffer_size(mPcm)) - avail +
                           static_cast<int64_t>(processingLatencyFrames());
    position->frames = std::max<int64_t>(position->frames - queued, 0);
    position->timeNs = audio_utils_ns_from_timespec(&timestamp);
    return ::android::OK;
}

void StreamOutSpeakers::closePcm() {
    if (mPcm != nullptr) {
        mAmps->report();
        pcm_close(mPcm);
        mPcm = nullptr;
    }
    if (mTuner != nullptr) {
        mTuner->reset();  // nothing of this playback in the next
    }
    if (mSurround != nullptr) {
        mSurround->reset();
    }
    mDiscard = false;  // try again on the next start
}

void StreamOutSpeakers::shutdown() {
    closePcm();
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
