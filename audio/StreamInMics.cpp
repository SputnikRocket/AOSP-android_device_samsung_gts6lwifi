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
 *
 * Apps that record 24 bits, floating point or 96 kHz get a stream of their
 * own in high resolution, which stock didn't have. The microphones' interface
 * runs in the format of the stream that starts it, and the ADSP converts it
 * for a second one.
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
#include <tinyalsa/pcm.h>
#include <unistd.h>

#include "CardMixer.h"
#include "ChannelBed.h"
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

constexpr unsigned int kCard = 0;

// The sound card's PCMs
struct Pcm {
    unsigned int device;
    const char* routeControl;  // the ADSP's route to it from the microphones' interface
};
// The second one: the ADSP's MultiMedia2 stream
constexpr Pcm kPcm = {.device = 1, .routeControl = "MultiMedia2 Mixer QUIN_MI2S_TX"};
constexpr Pcm kHighResolutionPcm = {.device = SharedPcm::kDevice,
                                    .routeControl = "MultiMedia8 Mixer QUIN_MI2S_TX"};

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

// The audio policy configuration's formats for the microphones
bool isSupportedFormat(const StreamContext& context) {
    const AudioFormatDescription& format = context.getFormat();
    return format.type == AudioFormatType::PCM &&
           (format.pcm == PcmType::INT_16_BIT || format.pcm == PcmType::INT_24_BIT ||
            format.pcm == PcmType::FLOAT_32_BIT);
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

// The ADSP's route from the microphones' interface to the stream, and the
// codec's from the microphones to the interface
void routeMics(CardMixer& mixer, const Pcm& pcm) {
    mixer.setValue(pcm.routeControl, 1);
    mixer.setEnum("ASP1TX1 Input 1", "IN1R");
    mixer.setEnum("ASP1TX2 Input 1", "IN1L");
}

bool isEchoCanceller(const std::shared_ptr<IEffect>& effect) {
    Descriptor descriptor;
    return effect != nullptr && effect->getDescriptor(&descriptor).isOk() &&
           descriptor.common.id.type == getEffectTypeUuidAcousticEchoCanceler();
}

}  // namespace

StreamInMics::StreamInMics(StreamContext&& context, const SinkMetadata& sinkMetadata,
                           const std::vector<MicrophoneInfo>& microphones,
                           std::shared_ptr<MicInput> input, std::shared_ptr<SharedPcm> sharedPcm,
                           std::shared_ptr<EchoReference> echo)
    : StreamIn(std::move(context), microphones),
      StreamCommonImpl(&mContextInstance, sinkMetadata),
      mSampleRate(getContext().getSampleRate()),
      mChannels(channelCount(getContext())),
      mFormat(getContext().getFormat().pcm),
      mHighResolution(mFormat != PcmType::INT_16_BIT || mSampleRate > 48000),
      mPeriodFrames(periodFramesAt(mSampleRate)),
      mGains(gainsFor(sinkMetadata, mChannels)),
      mRecording(isRecording(sinkMetadata)),
      mInput(std::move(input)),
      mSharedPcm(std::move(sharedPcm)),
      mEcho(std::move(echo)) {}

StreamInMics::~StreamInMics() {
    cleanupWorker();
}

::android::status_t StreamInMics::init(DriverCallbackInterface* /*callback*/) {
    if (!isSupportedFormat(getContext()) || !isMonoOrStereo(getContext()) || mSampleRate <= 0) {
        LOG(ERROR) << __func__
                   << ": unsupported configuration: " << getContext().getFormat().toString() << ", "
                   << getContext().getChannelLayout().toString() << ", " << mSampleRate << " Hz";
        return ::android::NO_INIT;
    }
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
    if (mHighResolution && !mSharedPcm->acquire()) {
        LOG(WARNING) << __func__ << ": a display's direct output has the PCM";
        mRetry.schedule();
        return;
    }

    struct pcm_config config = {};
    config.channels = kPcmChannels;
    config.rate = mSampleRate;
    config.format = mHighResolution ? PCM_FORMAT_S24_LE : PCM_FORMAT_S16_LE;
    config.period_size = mPeriodFrames;
    config.period_count = kPeriodCount;

    const Pcm& device = mHighResolution ? kHighResolutionPcm : kPcm;
    {
        CardMixer mixer;
        routeMics(mixer, device);
        mInput->startRecording(mixer, mGains);
    }
    mPcm = pcm_open(kCard, device.device, PCM_IN | PCM_MONOTONIC, &config);
    if (!pcm_is_ready(mPcm)) {
        LOG(ERROR) << __func__ << ": cannot open the microphones (card " << kCard << ", device "
                   << device.device << "): " << pcm_get_error(mPcm);
        closePcm();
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
    *actualFrameCount = frameCount;
    if (mPcm == nullptr && mRetry.isDue()) openPcm();

    const size_t count = frameCount * mChannels;
    if (mSamples.size() < frameCount * kPcmChannels) {
        mFrames.resize(frameCount * kPcmChannels);
        mSamples.resize(frameCount * kPcmChannels);
        mRecorded.resize(count);
    }
    // tinyalsa recovers from overruns itself: the sound card is gone
    if (mPcm != nullptr &&
        pcm_readi(mPcm, mFrames.data(), static_cast<unsigned int>(frameCount)) < 0) {
        LOG(WARNING) << __func__ << ": read failed: " << pcm_get_error(mPcm);
        closePcm();
        mRetry.schedule();
    }
    if (mPcm == nullptr) {
        std::fill_n(static_cast<uint8_t*>(buffer), frameCount * getContext().getFrameSize(), 0);
        usleep(static_cast<useconds_t>(frameCount * MICROS_PER_SECOND / mSampleRate));
        *latencyMs = StreamDescriptor::LATENCY_UNKNOWN;
        return ::android::OK;
    }
    // Floats keep the samples of either format as they are
    if (mHighResolution) {
        toFloat24(mFrames.data(), mSamples.data(), frameCount * kPcmChannels);
    } else {
        toFloat(reinterpret_cast<const int16_t*>(mFrames.data()), mSamples.data(),
                frameCount * kPcmChannels);
    }
    if (mTuner.has_value()) {
        mTuner->process(mSamples.data(), mRecorded.data(), frameCount);
    } else {
        const size_t first = mChannels == kPcmChannels ? 0 : kMainMic;
        for (size_t i = 0; i < count; i++) {
            mRecorded[i] = mSamples[i * kPcmChannels / mChannels + first];
        }
    }
    if (mFormat == PcmType::FLOAT_32_BIT) {
        std::copy_n(mRecorded.begin(), count, static_cast<float*>(buffer));
    } else if (mFormat == PcmType::INT_24_BIT) {
        toInt24(mRecorded.data(), static_cast<uint8_t*>(buffer), count);
    } else {
        toInt16(mRecorded.data(), static_cast<int16_t*>(buffer), count);
        cancelEcho(static_cast<int16_t*>(buffer), frameCount);
    }
    *latencyMs = static_cast<int32_t>((pcm_get_buffer_size(mPcm) + tuningLatencyFrames()) *
                                      MILLIS_PER_SECOND / mSampleRate);
    return ::android::OK;
}

// Not in high resolution: Android records its calls with the usual format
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
        mInput->stopRecording();
        if (mHighResolution) {
            CardMixer().setValue(kHighResolutionPcm.routeControl, 0);
            mSharedPcm->release();
        }
    }
}

void StreamInMics::shutdown() {
    closePcm();
    mStarted = false;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
