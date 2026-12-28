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
 * The sound for Bluetooth goes from AOSP's stream to the Bluetooth stack
 * through a port. The one here is AOSP's, which applies the surround sound to
 * what it is given first. The stream calls it with its lock held, but for
 * registering it, before there is a stream.
 */

#define LOG_TAG "AHAL_GtsBluetooth"

#include "BluetoothModule.h"

#include <mutex>
#include <vector>

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android/binder_status.h>

#include "ChannelBed.h"
#include "SurroundControl.h"
#include "SurroundSound.h"
#include "core-impl/DevicePortProxy.h"

using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::hardware::bluetooth::audio::ChannelMode;
using aidl::android::hardware::bluetooth::audio::PcmConfiguration;
using aidl::android::hardware::bluetooth::audio::PresentationPosition;
using aidl::android::media::audio::common::AudioDeviceDescription;
using aidl::android::media::audio::common::AudioDeviceType;
using android::bluetooth::audio::aidl::BluetoothAudioPort;
using android::bluetooth::audio::aidl::BluetoothAudioPortAidlIn;
using android::bluetooth::audio::aidl::BluetoothAudioPortAidlOut;

// The Bluetooth audio provider runs in this process, as in AOSP's module
extern "C" binder_status_t createIBluetoothAudioProviderFactory();

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// The samples of the codecs: 16 bits, or 24 for aptX HD and LHDC, and up to 32
// for LDAC. AOSP's module gives 24-bit ones to the port packed in three bytes.
bool isSupported(int bitsPerSample) {
    return bitsPerSample == 16 || bitsPerSample == 24 || bitsPerSample == 32;
}

void samplesToFloat(const void* samples, int bitsPerSample, float* out, size_t count) {
    if (bitsPerSample == 16) {
        toFloat(static_cast<const int16_t*>(samples), out, count);
    } else if (bitsPerSample == 24) {
        toFloat24(static_cast<const uint8_t*>(samples), out, count);
    } else {
        toFloat(static_cast<const int32_t*>(samples), out, count);
    }
}

void samplesFromFloat(const float* samples, int bitsPerSample, void* out, size_t count) {
    if (bitsPerSample == 16) {
        toInt16(samples, static_cast<int16_t*>(out), count);
    } else if (bitsPerSample == 24) {
        toInt24(samples, static_cast<uint8_t*>(out), count);
    } else {
        toInt32(samples, static_cast<int32_t*>(out), count);
    }
}

class SurroundPort final : public BluetoothAudioPortAidlOut {
  public:
    bool registerPort(const AudioDeviceDescription& description) override {
        {
            std::lock_guard guard(mLock);
            mA2dp = description.connection == AudioDeviceDescription::CONNECTION_BT_A2DP;
            // What says it is a speaker isn't on the listener's ears
            mOutput = description.type == AudioDeviceType::OUT_SPEAKER
                              ? SurroundSound::Output::kPlain
                              : SurroundSound::Output::kHeadphones;
        }
        return BluetoothAudioPortAidlOut::registerPort(description);
    }

    // Also each time it starts: nothing of the last playback in the next
    bool loadAudioConfig(PcmConfiguration& config) override {
        const bool loaded = BluetoothAudioPortAidlOut::loadAudioConfig(config);
        std::lock_guard guard(mLock);
        mSurround.reset();
        if (loaded && mA2dp && isSupported(config.bitsPerSample) &&
            config.channelMode == ChannelMode::STEREO && config.sampleRateHz > 0) {
            // The stream's own rate, once there is one: the port resamples
            // what it is given to the session's
            mSampleRate = mStreamSampleRate != 0 ? static_cast<int32_t>(mStreamSampleRate)
                                                 : config.sampleRateHz;
            mBitsPerSample = config.bitsPerSample;
            mSurround = std::make_unique<SurroundSound>(static_cast<float>(mSampleRate));
            mSurround->setOutput(mOutput);
            mControl.apply(*mSurround);
            mSurround->reset();
        }
        return loaded;
    }

    bool updateSourceMetadata(const SourceMetadata& metadata) const override {
        mControl.setTracks(metadata);
        return BluetoothAudioPortAidlOut::updateSourceMetadata(metadata);
    }

    size_t writeData(const void* buffer, size_t bytes) const override {
        {
            std::lock_guard guard(mLock);
            if (buffer != nullptr && mSurround != nullptr) {
                mControl.apply(*mSurround);
                if (mSurround->isRunning()) {
                    mBuffer.resize(bytes);
                    mSamples.resize(bytes / (mBitsPerSample / 8));
                    samplesToFloat(buffer, mBitsPerSample, mSamples.data(), mSamples.size());
                    mSurround->process(mSamples.data(), mSamples.data(),
                                       mSamples.size() / kStereoChannelCount);
                    samplesFromFloat(mSamples.data(), mBitsPerSample, mBuffer.data(),
                                     mSamples.size());
                    buffer = mBuffer.data();
                }
            }
        }
        return BluetoothAudioPortAidlOut::writeData(buffer, bytes);
    }

    // The sound is as much later as the processing takes
    bool getPresentationPosition(PresentationPosition& position) const override {
        const bool known = BluetoothAudioPortAidlOut::getPresentationPosition(position);
        std::lock_guard guard(mLock);
        if (known && mSurround != nullptr) {
            position.remoteDeviceAudioDelayNanos +=
                    static_cast<int64_t>(mSurround->latencyFrames()) * 1'000'000'000 / mSampleRate;
        }
        return known;
    }

  private:
    // The port's methods for the sound are const, as AOSP's keeps nothing
    mutable std::mutex mLock;
    mutable SurroundControl mControl;
    mutable std::vector<float> mSamples;
    mutable std::vector<uint8_t> mBuffer;
    std::unique_ptr<SurroundSound> mSurround;
    SurroundSound::Output mOutput = SurroundSound::Output::kHeadphones;
    int32_t mSampleRate = 48000;
    int mBitsPerSample = 16;
    bool mA2dp = false;
};

}  // namespace

BluetoothModule::BluetoothModule(std::unique_ptr<Configuration>&& config)
    // As AOSP's module: Android's audio service reads the same property
    : ModuleBluetoothBase(
              std::move(config),
              ::android::base::GetBoolProperty("bluetooth.sco.managed_by_audio", false)) {
    const binder_status_t status = createIBluetoothAudioProviderFactory();
    if (status != STATUS_OK) {
        LOG(ERROR) << __func__ << ": cannot create the Bluetooth audio provider: " << status;
    }
}

std::shared_ptr<BluetoothAudioPort> BluetoothModule::createProxyInstance(bool isInput) {
    if (isInput) return std::make_shared<BluetoothAudioPortAidlIn>();
    return std::make_shared<SurroundPort>();
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
