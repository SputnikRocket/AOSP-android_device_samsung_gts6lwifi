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
 * tree's sound card (FL, FR, RL, RR).
 *
 * Android plays stereo from its mixer, and gives an app's sound with more
 * channels as it is (the multichannel output). Either goes onto the four
 * corners of the screen (ChannelBed.cpp), onto the speakers that are at those
 * corners by the screen's rotation (SpeakerRouting.cpp), and through the
 * speakers' tuning for the volume (SpeakerDsp.cpp). The surround sound
 * (SurroundSound.cpp) makes the four corners from media instead, if the user
 * turned it on, and has it follow how the tablet is held (GravitySensor.cpp),
 * with another switch. Sound with more channels has its surround already, and
 * goes without, unless the user turned it on for that as well.
 */

#define LOG_TAG "AHAL_StreamOutSpeakers"

#include "StreamOutSpeakers.h"

#include <algorithm>
#include <ctime>
#include <string>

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

AudioFormatDescription pcmFormat(PcmType type) {
    return {.type = AudioFormatType::PCM, .pcm = type};
}

// The channels' positions, as a mask; 0 if they have none
uint32_t channelMask(const AudioChannelLayout& layout) {
    return layout.getTag() == AudioChannelLayout::Tag::layoutMask
                   ? static_cast<uint32_t>(layout.get<AudioChannelLayout::Tag::layoutMask>())
                   : 0;
}

}  // namespace

StreamOutSpeakers::StreamOutSpeakers(StreamContext&& context, const SourceMetadata& sourceMetadata,
                                     const std::optional<AudioOffloadInfo>& offloadInfo,
                                     const SpeakerPcm& pcm,
                                     std::shared_ptr<const RotationState> rotation,
                                     std::shared_ptr<SpeakerAmps> amps,
                                     std::shared_ptr<EchoReference> echo,
                                     std::shared_ptr<GravitySensor> gravity)
    : StreamOut(std::move(context), offloadInfo),
      StreamCommonImpl(&mContextInstance, sourceMetadata),
      StreamOutHwVolumeHelper(&mContextInstance),
      mPcmConfig(pcm),
      mRotation(std::move(rotation)),
      mAmps(std::move(amps)),
      mSampleRate(getContext().getSampleRate()),
      mSurroundControl(pcm.direct),
      mBed(channelMask(getContext().getChannelLayout()),
           static_cast<float>(std::max(mSampleRate, 1))),
      mGravity(std::move(gravity)),
      mRouter(currentRouting()),
      mEcho(std::move(echo)) {
    if (mPcmConfig.direct) {
        // Silent until AudioFlinger sets the volume, which it does first
        mChannelVolumes.assign(mBed.inputChannels(), 0);
    }
    updateVolumeStep(sourceMetadata);
    mSurroundControl.setTracks(sourceMetadata);
}

StreamOutSpeakers::~StreamOutSpeakers() {
    cleanupWorker();
}

// What the audio policy configuration has for the output
bool StreamOutSpeakers::isSupported() const {
    const AudioFormatDescription& format = getContext().getFormat();
    if (mSampleRate <= 0 || !mBed.isValid()) return false;
    if (!mPcmConfig.direct && !mBed.isStereo()) return false;
    return format == pcmFormat(PcmType::INT_16_BIT) || format == pcmFormat(PcmType::FLOAT_32_BIT);
}

::android::status_t StreamOutSpeakers::init(DriverCallbackInterface* /*callback*/) {
    if (!isSupported()) {
        LOG(ERROR) << __func__
                   << ": unsupported configuration: " << getContext().getFormat().toString() << ", "
                   << getContext().getChannelLayout().toString() << ", " << mSampleRate << " Hz";
        return ::android::NO_INIT;
    }
    if (mPcmConfig.direct) {
        // Without its PCM (an older kernel), Android falls back to its mixer
        const std::string node = "/dev/snd/pcmC" + std::to_string(kCard) + "D" +
                                 std::to_string(mPcmConfig.device) + "p";
        if (access(node.c_str(), W_OK) != 0) {
            PLOG(ERROR) << __func__ << ": no multichannel output: " << node;
            return ::android::NO_INIT;
        }
    }
    mTuner = std::make_unique<SpeakerTuner>(static_cast<float>(mSampleRate));
    if (mPcmConfig.surround) {
        mSurround =
                std::make_unique<SurroundSound>(static_cast<float>(mSampleRate), mBed.channels());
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

ndk::ScopedAStatus StreamOutSpeakers::getHwVolume(std::vector<float>* _aidl_return) {
    return mPcmConfig.direct ? getHwVolumeImpl(_aidl_return) : StreamOut::getHwVolume(_aidl_return);
}

ndk::ScopedAStatus StreamOutSpeakers::setHwVolume(const std::vector<float>& in_channelVolumes) {
    if (!mPcmConfig.direct) return StreamOut::setHwVolume(in_channelVolumes);
    ndk::ScopedAStatus status = setHwVolumeImpl(in_channelVolumes);
    if (status.isOk()) {
        std::lock_guard guard(mVolumeLock);
        mChannelVolumes = in_channelVolumes;
    }
    return status;
}

void StreamOutSpeakers::applyHwVolume() {
    if (!mPcmConfig.direct) return;
    std::lock_guard guard(mVolumeLock);
    mBed.setVolumes(mChannelVolumes);
}

::android::status_t StreamOutSpeakers::drain(StreamDescriptor::DrainMode) {
    if (mPcm == nullptr) {
        return ::android::OK;
    }
    // Silence, to bring the last of the sound out of the processing, and to
    // fill the period it ends in, as the ADSP only plays whole ones
    const size_t period = mPcmConfig.periodFrames;
    const size_t periods = (processingLatencyFrames() + period - 1) / period + 1;
    reserve(period);
    for (size_t i = 0; i < periods; i++) {
        std::fill_n(mBedFrames.begin(), period * mBed.channels(), 0.0f);
        if (play(period) != ::android::OK) return ::android::OK;
    }
    // The last of these periods can still be in the sound card's buffer
    usleep(static_cast<useconds_t>((pcm_get_buffer_size(mPcm) - period) * MICROS_PER_SECOND /
                                   mSampleRate));
    return ::android::OK;
}

::android::status_t StreamOutSpeakers::flush() {
    return ::android::OK;
}

::android::status_t StreamOutSpeakers::pause() {
    return ::android::OK;
}

::android::status_t StreamOutSpeakers::standby() {
    shutdown();
    return ::android::OK;
}

::android::status_t StreamOutSpeakers::start() {
    if (mStarted) {
        return ::android::OK;  // resuming after a pause
    }
    mStarted = true;

    const bool tuning = ::android::base::GetBoolProperty(kTuningProperty, true);
    if (tuning != mTuningEnabled) {
        LOG(INFO) << __func__ << ": speaker tuning " << (tuning ? "on" : "off");
        mTuningEnabled = tuning;
    }
    applyHwVolume();
    mBed.reset();
    if (mSurround != nullptr) {
        // As the user has it now, from the first sound on
        mSurroundControl.apply(*mSurround);
        mSurround->reset();
    }
    openPcm();
    return ::android::OK;
}

// Without the PCM, Android's playback goes on, and the log says why there is
// no sound
void StreamOutSpeakers::openPcm() {
    struct pcm_config config = {};
    config.channels = kSpeakerCount;
    config.rate = mSampleRate;
    config.format = PCM_FORMAT_S32_LE;  // the ADSP uses the upper 24 bits
    config.period_size = mPcmConfig.periodFrames;
    config.period_count = mPcmConfig.periodCount;
    config.start_threshold = mPcmConfig.startFrames;
    config.stop_threshold = stopThreshold(mPcmConfig.periodFrames, mPcmConfig.periodCount);

    mAmps->acquire(mPcmConfig.routeControl);
    mPcm = pcm_open(kCard, mPcmConfig.device, PCM_OUT | PCM_MONOTONIC, &config);
    if (!pcm_is_ready(mPcm)) {
        LOG(ERROR) << __func__ << ": cannot open the speakers (card " << kCard << ", device "
                   << mPcmConfig.device << "): " << pcm_get_error(mPcm);
        pcm_close(mPcm);
        mPcm = nullptr;
        mAmps->release();
        mRetry.schedule();
        return;
    }
    if (const unsigned int frames = config.period_size * config.period_count;
        pcm_get_buffer_size(mPcm) != frames) {
        LOG(ERROR) << __func__ << ": the sound card's buffer has " << pcm_get_buffer_size(mPcm)
                   << " frames, not " << frames;
    }

    // Preparing the PCM turns the amplifiers on, and runs their DSPs
    if (pcm_prepare(mPcm) != 0) {
        LOG(WARNING) << __func__ << ": cannot prepare the speakers: " << pcm_get_error(mPcm);
    } else {
        mAmps->calibrate();
    }
}

void StreamOutSpeakers::applySurround(size_t frameCount) {
    if (mSurround == nullptr) {
        return;
    }
    // The natural orientation is the wide one
    const Rotation rotation = toRotation(mRotation->load(std::memory_order_relaxed));
    const bool wide = rotation == Rotation::kDeg0 || rotation == Rotation::kDeg180;
    mSurround->setOutput(wide ? SurroundSound::Output::kSpeakersWide
                              : SurroundSound::Output::kSpeakersNarrow);
    mSurroundControl.apply(*mSurround);
    applyPitch(rotation);
    mSurround->process(mBedFrames.data(), mCornerFrames.data(), frameCount);
}

// The sensor is only on while the user has the surround sound follow it, and
// something plays
void StreamOutSpeakers::applyPitch(Rotation rotation) {
    const bool follows = mSurroundControl.followsPitch();
    mGravity.setActive(follows);
    if (!follows) {
        mSurround->setPitch(std::nullopt);
        return;
    }
    // Without a pitch, with the tablet on its side, the last one stays
    const std::optional<Gravity> gravity = mGravity.gravity();
    if (gravity.has_value()) {
        if (const auto pitch = screenPitchDegrees(*gravity, rotation); pitch.has_value()) {
            mSurround->setPitch(pitch);
        }
    }
}

Routing StreamOutSpeakers::currentRouting() const {
    return routingFor(toRotation(mRotation->load(std::memory_order_relaxed)));
}

void StreamOutSpeakers::reserve(size_t frameCount) {
    if (mBuffer.size() < frameCount * kSpeakerCount) {
        mBedFrames.resize(frameCount * mBed.channels());
        mCornerFrames.resize(frameCount * kCornerCount);
        mSpeakerFrames.resize(frameCount * kSpeakerCount);
        mBuffer.resize(frameCount * kSpeakerCount);
    }
}

// The bed's frames, to the sound card
::android::status_t StreamOutSpeakers::play(size_t frameCount) {
    mBed.toCorners(mBedFrames.data(), mCornerFrames.data(), frameCount);
    applySurround(frameCount);
    const Routing routing = currentRouting();
    mRouter.route(mCornerFrames.data(), mSpeakerFrames.data(), frameCount, routing);
    if (mTuningEnabled) {
        mTuner->process(mSpeakerFrames.data(), frameCount,
                        mVolumeStep.load(std::memory_order_relaxed));
    }
    toInt32(mSpeakerFrames.data(), mBuffer.data(), frameCount * kSpeakerCount);

    // tinyalsa recovers from underruns itself: the sound card is gone
    if (pcm_writei(mPcm, mBuffer.data(), static_cast<unsigned int>(frameCount)) < 0) {
        LOG(WARNING) << __func__ << ": write failed: " << pcm_get_error(mPcm);
        closePcm(true);
        mRetry.schedule();
        return ::android::INVALID_OPERATION;
    }
    if (mEcho.isNeeded()) tellEchoCanceller(routing, frameCount);
    return ::android::OK;
}

// The speakers' frames that were just written, as the two channels of the
// screen's sides
void StreamOutSpeakers::tellEchoCanceller(const Routing& routing, size_t frameCount) {
    const std::optional<int64_t> played = playbackTimeNs(mPcm, frameCount, mSampleRate);
    if (!played.has_value()) return;

    mEchoFrames.assign(frameCount * EchoReference::kChannels, 0.0f);
    for (size_t frame = 0; frame < frameCount; frame++) {
        for (size_t speaker = 0; speaker < kSpeakerCount; speaker++) {
            const Corner corner = routing[speaker];
            const size_t channel = corner == kTopLeft || corner == kBottomLeft ? 0 : 1;
            mEchoFrames[frame * EchoReference::kChannels + channel] +=
                    0.5f * mSpeakerFrames[frame * kSpeakerCount + speaker];
        }
    }
    mEcho.write(mEchoFrames.data(), frameCount, *played);
}

::android::status_t StreamOutSpeakers::transfer(void* buffer, size_t frameCount,
                                                size_t* actualFrameCount, int32_t* latencyMs) {
    if (!mStarted) {
        LOG(ERROR) << __func__ << ": the stream is not started";
        return ::android::NO_INIT;
    }
    *actualFrameCount = frameCount;
    if (mPcm == nullptr && mRetry.isDue()) openPcm();
    if (mPcm == nullptr) {
        usleep(static_cast<useconds_t>(frameCount * MICROS_PER_SECOND / mSampleRate));
        *latencyMs = StreamDescriptor::LATENCY_UNKNOWN;
        return ::android::OK;
    }

    reserve(frameCount);
    applyHwVolume();
    if (getContext().getFormat().pcm == PcmType::FLOAT_32_BIT) {
        mBed.gather(static_cast<const float*>(buffer), mBedFrames.data(), frameCount);
    } else {
        mBed.gather(static_cast<const int16_t*>(buffer), mBedFrames.data(), frameCount);
    }
    if (play(frameCount) != ::android::OK) {
        *latencyMs = StreamDescriptor::LATENCY_UNKNOWN;
        return ::android::OK;
    }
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

void StreamOutSpeakers::closePcm(bool lost) {
    if (mPcm != nullptr) {
        if (!lost) mAmps->report();
        pcm_close(mPcm);
        mPcm = nullptr;
        mAmps->release();
    }
    if (mTuner != nullptr) {
        mTuner->reset();  // nothing of this playback in the next
    }
    if (mSurround != nullptr) {
        mSurround->reset();
    }
}

void StreamOutSpeakers::shutdown() {
    mGravity.setActive(false);
    closePcm();
    mStarted = false;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
