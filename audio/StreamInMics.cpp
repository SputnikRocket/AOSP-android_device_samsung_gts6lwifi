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
 * The two microphones, as one stream. They are on the CS48L33 codec, main on
 * IN1L and sub on IN1R, which its ASP1 sends to the ADSP on Quinary MI2S; the
 * sound card's capture PCM (the ADSP's MultiMedia2 stream) records them, in
 * stereo. The codec's routing, filter and gains are stock's (its mixer paths,
 * for the CS48L32 family): ASP1's first channel is the sub microphone and its
 * second the main one, as stock's stereo paths have them, and mono is the
 * main microphone, as stock's. Recordings have stock's processing as well
 * (MicTuning.h).
 */

#define LOG_TAG "AHAL_StreamInMics"

#include "StreamInMics.h"

#include <algorithm>
#include <ctime>
#include <string>
#include <utility>

#include <aidl/android/media/audio/common/AudioSource.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <audio_utils/clock.h>
#include <system/audio_effects/effect_uuid.h>
#include <tinyalsa/mixer.h>
#include <tinyalsa/pcm.h>
#include <unistd.h>

#include "SoundCard.h"

using aidl::android::hardware::audio::common::SinkMetadata;
using aidl::android::hardware::audio::effect::Descriptor;
using aidl::android::hardware::audio::effect::getEffectTypeUuidAcousticEchoCanceler;
using aidl::android::hardware::audio::effect::IEffect;
using aidl::android::media::audio::common::AudioChannelLayout;
using aidl::android::media::audio::common::AudioFormatDescription;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::AudioSource;
using aidl::android::media::audio::common::MicrophoneInfo;
using aidl::android::media::audio::common::PcmType;

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// Set to false to record without the microphones' tuning, from the next
// start: for comparison
constexpr char kTuningProperty[] = "vendor.audio.mic_tuning";

// The sound card's second PCM: the ADSP's MultiMedia2 stream
constexpr unsigned int kCard = 0;
constexpr unsigned int kDevice = 1;

constexpr unsigned int kPcmChannels = kMicCount;

// Stock's gains: 15 dB, but 11 dB for stereo recording, and 16 dB more,
// digitally, for voice recognition
constexpr MicGains kGains = {.analog = 15, .digital = 128};
constexpr MicGains kStereoGains = {.analog = 11, .digital = 128};
constexpr MicGains kVoiceRecognitionGains = {.analog = 15, .digital = 160};

size_t channelCount(const StreamContext& context) {
    return context.getChannelLayout() == AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                                                 AudioChannelLayout::LAYOUT_STEREO)
                   ? 2
                   : 1;
}

bool isPcm16(const StreamContext& context) {
    return context.getFormat() ==
           AudioFormatDescription{.type = AudioFormatType::PCM, .pcm = PcmType::INT_16_BIT};
}

bool isMonoOrStereo(const StreamContext& context) {
    const AudioChannelLayout& layout = context.getChannelLayout();
    return layout == AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                             AudioChannelLayout::LAYOUT_MONO) ||
           layout == AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                             AudioChannelLayout::LAYOUT_STEREO);
}

MicGains gainsFor(const SinkMetadata& metadata, size_t channels) {
    const bool voiceRecognition = std::any_of(
            metadata.tracks.begin(), metadata.tracks.end(),
            [](const auto& track) { return track.source == AudioSource::VOICE_RECOGNITION; });
    if (voiceRecognition) {
        return kVoiceRecognitionGains;
    }
    return channels == 2 ? kStereoGains : kGains;
}

// Whether a stream is a plain recording, which stock processes. The other
// sources need the microphones as they are: Android's own processing for
// calls, speech recognizers, and the apps that ask for unprocessed sound.
bool isRecording(const SinkMetadata& metadata) {
    return !metadata.tracks.empty() &&
           std::all_of(metadata.tracks.begin(), metadata.tracks.end(), [](const auto& track) {
               return track.source == AudioSource::DEFAULT || track.source == AudioSource::MIC ||
                      track.source == AudioSource::CAMCORDER;
           });
}

bool setValue(struct mixer* mixer, const char* name, int value) {
    struct mixer_ctl* ctl = mixer_get_ctl_by_name(mixer, name);
    if (ctl == nullptr) {
        LOG(ERROR) << "no mixer control \"" << name << "\"";
        return false;
    }
    bool ok = true;
    for (unsigned int i = 0; i < mixer_ctl_get_num_values(ctl); i++) {
        ok = mixer_ctl_set_value(ctl, i, value) == 0 && ok;
    }
    if (!ok) {
        LOG(ERROR) << "cannot set \"" << name << "\" to " << value;
    }
    return ok;
}

bool setEnum(struct mixer* mixer, const char* name, const char* value) {
    struct mixer_ctl* ctl = mixer_get_ctl_by_name(mixer, name);
    if (ctl == nullptr) {
        LOG(ERROR) << "no mixer control \"" << name << "\"";
        return false;
    }
    if (mixer_ctl_set_enum_by_string(ctl, value) != 0) {
        LOG(ERROR) << "cannot set \"" << name << "\" to " << value;
        return false;
    }
    return true;
}

// The ADSP's route from the microphones' interface to the stream, and the
// codec's from the microphones to the interface
bool routeMics(const MicGains& gains) {
    struct mixer* mixer = mixer_open(kCard);
    if (mixer == nullptr) {
        LOG(ERROR) << __func__ << ": cannot open the mixer of card " << kCard;
        return false;
    }
    bool ok = setValue(mixer, "MultiMedia2 Mixer QUIN_MI2S_TX", 1);
    ok = setEnum(mixer, "ASP1TX1 Input 1", "IN1R") && ok;
    ok = setEnum(mixer, "ASP1TX2 Input 1", "IN1L") && ok;
    ok = setValue(mixer, "IN1L HPF Switch", 1) && ok;
    ok = setValue(mixer, "IN1R HPF Switch", 1) && ok;
    ok = setEnum(mixer, "IN HPF Cutoff Frequency", "40Hz") && ok;
    ok = setEnum(mixer, "Input Ramp Up", "8ms/6dB") && ok;
    ok = setValue(mixer, "IN1L Volume", gains.analog) && ok;
    ok = setValue(mixer, "IN1R Volume", gains.analog) && ok;
    ok = setValue(mixer, "IN1L Digital Volume", gains.digital) && ok;
    ok = setValue(mixer, "IN1R Digital Volume", gains.digital) && ok;
    mixer_close(mixer);
    return ok;
}

bool isEchoCanceller(const std::shared_ptr<IEffect>& effect) {
    Descriptor descriptor;
    return effect != nullptr && effect->getDescriptor(&descriptor).isOk() &&
           descriptor.common.id.type == getEffectTypeUuidAcousticEchoCanceler();
}

}  // namespace

StreamInMics::StreamInMics(StreamContext&& context, const SinkMetadata& sinkMetadata,
                           const std::vector<MicrophoneInfo>& microphones,
                           std::shared_ptr<EchoReference> echo)
    : StreamIn(std::move(context), microphones),
      StreamCommonImpl(&mContextInstance, sinkMetadata),
      mSampleRate(getContext().getSampleRate()),
      mChannels(channelCount(getContext())),
      mGains(gainsFor(sinkMetadata, mChannels)),
      mRecording(isRecording(sinkMetadata)),
      mEcho(std::move(echo)) {}

StreamInMics::~StreamInMics() {
    cleanupWorker();
}

::android::status_t StreamInMics::init(DriverCallbackInterface* /*callback*/) {
    // The audio policy configuration's formats for the microphones
    if (!isPcm16(getContext()) || !isMonoOrStereo(getContext()) || mSampleRate <= 0) {
        LOG(ERROR) << __func__
                   << ": unsupported configuration: " << getContext().getFormat().toString() << ", "
                   << getContext().getChannelLayout().toString() << ", " << mSampleRate << " Hz";
        return ::android::NO_INIT;
    }
    mBuffer.resize(getContext().getBufferSizeInFrames() * kPcmChannels);
    return ::android::OK;
}

::android::status_t StreamInMics::drain(StreamDescriptor::DrainMode) {
    return ::android::OK;
}

::android::status_t StreamInMics::flush() {
    return ::android::OK;
}

::android::status_t StreamInMics::pause() {
    return ::android::OK;
}

::android::status_t StreamInMics::standby() {
    shutdown();
    return ::android::OK;
}

::android::status_t StreamInMics::start() {
    if (mStarted) {
        return ::android::OK;  // resuming after a pause
    }
    mStarted = true;

    mTuner.reset();
    if (mRecording && ::android::base::GetBoolProperty(kTuningProperty, true)) {
        mTuner.emplace(mSampleRate, mChannels);
    }
    openPcm();
    return ::android::OK;
}

// Without the PCM, Android's recording goes on, and the log says why it is
// silent
void StreamInMics::openPcm() {
    struct pcm_config config = {};
    config.channels = kPcmChannels;
    config.rate = mSampleRate;
    config.format = PCM_FORMAT_S16_LE;
    config.period_size = kPeriodFrames;
    config.period_count = kPeriodCount;

    routeMics(mGains);
    mPcm = pcm_open(kCard, kDevice, PCM_IN | PCM_MONOTONIC, &config);
    if (!pcm_is_ready(mPcm)) {
        LOG(ERROR) << __func__ << ": cannot open the microphones (card " << kCard << ", device "
                   << kDevice << "): " << pcm_get_error(mPcm);
        pcm_close(mPcm);
        mPcm = nullptr;
        mRetry.schedule();
        return;
    }
    if (pcm_prepare(mPcm) != 0) {
        LOG(WARNING) << __func__ << ": cannot prepare the microphones: " << pcm_get_error(mPcm);
    }
}

::android::status_t StreamInMics::transfer(void* buffer, size_t frameCount,
                                           size_t* actualFrameCount, int32_t* latencyMs) {
    if (!mStarted) {
        LOG(ERROR) << __func__ << ": the stream is not started";
        return ::android::NO_INIT;
    }
    auto* out = static_cast<int16_t*>(buffer);
    *actualFrameCount = frameCount;
    if (mPcm == nullptr && mRetry.isDue()) openPcm();

    if (mBuffer.size() < frameCount * kPcmChannels) {
        mBuffer.resize(frameCount * kPcmChannels);
    }
    // tinyalsa recovers from overruns itself: the sound card is gone
    if (mPcm != nullptr &&
        pcm_readi(mPcm, mBuffer.data(), static_cast<unsigned int>(frameCount)) < 0) {
        LOG(WARNING) << __func__ << ": read failed: " << pcm_get_error(mPcm);
        closePcm();
        mRetry.schedule();
    }
    if (mPcm == nullptr) {
        std::fill_n(out, frameCount * mChannels, 0);
        usleep(static_cast<useconds_t>(frameCount * MICROS_PER_SECOND / mSampleRate));
        *latencyMs = StreamDescriptor::LATENCY_UNKNOWN;
        return ::android::OK;
    }
    if (mTuner.has_value()) {
        mTuner->process(mBuffer.data(), out, frameCount);
    } else if (mChannels == kPcmChannels) {
        std::copy(mBuffer.begin(), mBuffer.begin() + frameCount * kPcmChannels, out);
    } else {
        for (size_t i = 0; i < frameCount; i++) {
            out[i] = mBuffer[i * kPcmChannels + kMainMic];
        }
    }
    cancelEcho(out, frameCount);
    *latencyMs = static_cast<int32_t>((pcm_get_buffer_size(mPcm) + tuningLatencyFrames()) *
                                      MILLIS_PER_SECOND / mSampleRate);
    return ::android::OK;
}

void StreamInMics::cancelEcho(int16_t* frames, size_t frameCount) {
    if (!mCancelsEcho || mSampleRate != EchoReference::kSampleRate) {
        mCanceller.reset();
        return;
    }
    if (!mCanceller.has_value()) mCanceller.emplace(mEcho, mChannels);
    mCanceller->process(frames, frameCount, captureTimeNs(mPcm, mSampleRate));
}

// The position counts the frames read: add those captured, not read yet, and
// those that are still to come out of the tuning.
::android::status_t StreamInMics::refinePosition(StreamDescriptor::Position* position) {
    if (mPcm == nullptr) {
        return ::android::OK;
    }
    unsigned int avail;
    struct timespec timestamp;
    if (pcm_get_htimestamp(mPcm, &avail, &timestamp) != 0) {
        return ::android::OK;  // not running yet
    }
    position->frames += avail + tuningLatencyFrames();
    position->timeNs = audio_utils_ns_from_timespec(&timestamp);
    return ::android::OK;
}

size_t StreamInMics::tuningLatencyFrames() const {
    return mTuner.has_value() ? mTuner->latencyFrames() : 0;
}

// AudioFlinger tells the stream of the effects on it that are on, and goes on
// with its own processing in any case
ndk::ScopedAStatus StreamInMics::addEffect(const std::shared_ptr<IEffect>& in_effect) {
    if (!isEchoCanceller(in_effect)) return StreamCommonImpl::addEffect(in_effect);
    LOG(DEBUG) << __func__ << ": cancels the echo";
    mCancelsEcho = true;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus StreamInMics::removeEffect(const std::shared_ptr<IEffect>& in_effect) {
    if (!isEchoCanceller(in_effect)) return StreamCommonImpl::removeEffect(in_effect);
    LOG(DEBUG) << __func__ << ": leaves the echo";
    mCancelsEcho = false;
    return ndk::ScopedAStatus::ok();
}

void StreamInMics::closePcm() {
    mCanceller.reset();  // nothing needs the outputs' sound any more
    if (mPcm != nullptr) {
        pcm_close(mPcm);
        mPcm = nullptr;
    }
}

void StreamInMics::shutdown() {
    closePcm();
    mStarted = false;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
