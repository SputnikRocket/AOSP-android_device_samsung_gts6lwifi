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

#define LOG_TAG "AHAL_GtsStreamOutUsb"

#include "StreamOutUsb.h"

#include <algorithm>
#include <string>
#include <utility>

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <audio_utils/clock.h>
#include <error/expected_utils.h>
#include <tinyalsa/mixer.h>
#include <tinyalsa/pcm.h>
#include <unistd.h>

#include "CardMixer.h"
#include "usb/UsbAlsaMixerControl.h"

using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::media::audio::common::AudioChannelLayout;
using aidl::android::media::audio::common::AudioFormatDescription;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::PcmType;

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// Off unless "1": SoundSettingsActivity.java sets it
constexpr char kEnabledProperty[] = "persist.sys.gts6lwifi.usb_dsp";

// The sound card's last PCM: the ADSP's MultiMedia7 stream
constexpr unsigned int kCard = 0;
constexpr unsigned int kDevice = 11;
constexpr char kRouteControl[] = "USB_RX Audio Mixer MultiMedia7";
constexpr unsigned int kChannels = 2;
constexpr int kSampleRate = 48000;

// The ADSP plays on the headphones that were plugged in last. The kernel has
// a control for it on the headphones' own sound card: the card through which
// they can be played on, or -1.
bool isDspsDevice(const alsa::DeviceProfile& device) {
    struct mixer* mixer = mixer_open(device.card);
    if (mixer == nullptr) return false;
    const std::string name = "USB Offload Playback Card Route PCM#" + std::to_string(device.device);
    struct mixer_ctl* ctl = mixer_get_ctl_by_name(mixer, name.c_str());
    const bool isDsps = ctl != nullptr && mixer_ctl_get_value(ctl, 0) == static_cast<int>(kCard);
    mixer_close(mixer);
    return isDsps;
}

}  // namespace

const AudioChannelLayout StreamOutUsb::kChannelLayout =
        AudioChannelLayout::make<AudioChannelLayout::layoutMask>(AudioChannelLayout::LAYOUT_STEREO);

bool StreamOutUsb::isForDsp(const AudioFormatDescription& format, const AudioChannelLayout& layout,
                            int sampleRate) {
    return format.type == AudioFormatType::PCM && format.pcm == PcmType::INT_16_BIT &&
           layout == kChannelLayout && sampleRate == kSampleRate &&
           ::android::base::GetBoolProperty(kEnabledProperty, false);
}

StreamOutUsb::StreamOutUsb(StreamContext&& context, const SourceMetadata& sourceMetadata)
    : StreamOut(std::move(context), std::nullopt /*offloadInfo*/),
      StreamUsb(&mContextInstance, sourceMetadata),
      StreamOutHwVolumeHelper(&mContextInstance) {}

StreamOutUsb::~StreamOutUsb() {
    cleanupWorker();
}

::android::status_t StreamOutUsb::start() {
    if (mDspPcm != nullptr) return ::android::OK;  // resuming after a pause
    if (mAlsaDeviceProxies.empty() && openDspPcm()) return ::android::OK;
    return StreamUsb::start();
}

bool StreamOutUsb::openDspPcm() {
    const std::vector<alsa::DeviceProfile> devices = getDeviceProfiles();
    if (devices.size() != 1 || !isDspsDevice(devices[0])) return false;

    struct pcm_config config = {};
    config.channels = kChannels;
    config.rate = kSampleRate;
    config.format = PCM_FORMAT_S16_LE;
    config.period_size = kPeriodFrames;
    config.period_count = kPeriodCount;
    config.start_threshold = kPeriodFrames * kPeriodCount / 2;
    config.stop_threshold = stopThreshold(kPeriodFrames, kPeriodCount);

    CardMixer().setValue(kRouteControl, 1);
    mDspPcm = pcm_open(kCard, kDevice, PCM_OUT | PCM_MONOTONIC, &config);
    // The ADSP asks for the headphones when its port starts, in prepare
    if (!pcm_is_ready(mDspPcm) || pcm_prepare(mDspPcm) != 0) {
        LOG(WARNING) << __func__ << ": the ADSP can't play on " << devices[0] << ": "
                     << pcm_get_error(mDspPcm);
        closeDspPcm();
        return false;
    }
    LOG(DEBUG) << __func__ << ": the ADSP plays on " << devices[0];
    return true;
}

void StreamOutUsb::closeDspPcm() {
    if (mDspPcm == nullptr) return;
    pcm_close(mDspPcm);
    mDspPcm = nullptr;
    CardMixer().setValue(kRouteControl, 0);
}

::android::status_t StreamOutUsb::transfer(void* buffer, size_t frameCount,
                                           size_t* actualFrameCount, int32_t* latencyMs) {
    // AOSP's stream starts again on other headphones by itself, too
    if (mDspPcm == nullptr || mConnectedDevicesUpdated.load(std::memory_order_acquire)) {
        return StreamUsb::transfer(buffer, frameCount, actualFrameCount, latencyMs);
    }
    // tinyalsa recovers from underruns itself: the ADSP or the headphones are
    // gone. AOSP's stream applies the gain itself.
    const float gain = mGain;
    alsa::applyGain(buffer, gain, frameCount * mFrameSizeBytes, PCM_FORMAT_S16_LE, kChannels);
    if (pcm_writei(mDspPcm, buffer, static_cast<unsigned int>(frameCount)) < 0) {
        LOG(WARNING) << __func__ << ": write failed: " << pcm_get_error(mDspPcm);
        closeDspPcm();
        if (const auto status = StreamUsb::start(); status != ::android::OK) return status;
        *actualFrameCount = frameCount;  // this buffer is lost
        *latencyMs = StreamDescriptor::LATENCY_UNKNOWN;
        return ::android::OK;
    }
    *actualFrameCount = frameCount;
    *latencyMs =
            static_cast<int32_t>(pcm_get_buffer_size(mDspPcm) * MILLIS_PER_SECOND / kSampleRate);
    return ::android::OK;
}

::android::status_t StreamOutUsb::drain(StreamDescriptor::DrainMode mode) {
    if (mDspPcm == nullptr) return StreamUsb::drain(mode);
    usleep(static_cast<useconds_t>(pcm_get_buffer_size(mDspPcm) * MICROS_PER_SECOND / kSampleRate));
    return ::android::OK;
}

// The position counts the frames written: take off those not played yet
::android::status_t StreamOutUsb::refinePosition(StreamDescriptor::Position* position) {
    if (mDspPcm == nullptr) return StreamUsb::refinePosition(position);
    unsigned int avail;
    struct timespec timestamp;
    if (pcm_get_htimestamp(mDspPcm, &avail, &timestamp) != 0) {
        return ::android::OK;  // not running yet
    }
    const int64_t queued = static_cast<int64_t>(pcm_get_buffer_size(mDspPcm)) - avail;
    position->frames = std::max<int64_t>(position->frames - queued, 0);
    position->timeNs = audio_utils_ns_from_timespec(&timestamp);
    return ::android::OK;
}

::android::status_t StreamOutUsb::standby() {
    closeDspPcm();
    return StreamUsb::standby();
}

void StreamOutUsb::shutdown() {
    closeDspPcm();
    StreamUsb::shutdown();
}

ndk::ScopedAStatus StreamOutUsb::getHwVolume(std::vector<float>* _aidl_return) {
    return getHwVolumeImpl(_aidl_return);
}

// As AOSP's stream (its StreamOutUsb, which can't be derived from): the
// headphones' own volume, which is the same with the ADSP
ndk::ScopedAStatus StreamOutUsb::setHwVolume(const std::vector<float>& in_channelVolumes) {
    const std::vector<float> currentVolumes = mHwVolumes;
    RETURN_STATUS_IF_ERROR(setHwVolumeImpl(in_channelVolumes));
    for (const auto& device : getConnectedDevices()) {
        const auto profile = alsa::getDeviceProfile(device, mIsInput);
        if (!profile.has_value()) continue;
        if (auto status = usb::UsbAlsaMixerControl::getInstance().setVolumes(profile->card,
                                                                             in_channelVolumes);
            !status.isOk()) {
            LOG(ERROR) << __func__ << ": cannot set the volume of " << *profile;
            mHwVolumes = currentVolumes;
            return status;
        }
    }
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
