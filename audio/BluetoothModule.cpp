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
        if (loaded && mA2dp && config.bitsPerSample == 16 &&
            config.channelMode == ChannelMode::STEREO && config.sampleRateHz > 0) {
            // The stream's own rate, once there is one: the port resamples
            // what it is given to the session's
            mSampleRate = mStreamSampleRate != 0 ? static_cast<int32_t>(mStreamSampleRate)
                                                 : config.sampleRateHz;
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
                    mBuffer.resize(bytes / sizeof(int16_t));
                    mSamples.resize(mBuffer.size());
                    toFloat(static_cast<const int16_t*>(buffer), mSamples.data(), mSamples.size());
                    mSurround->process(mSamples.data(), mSamples.data(),
                                       mSamples.size() / kStereoChannelCount);
                    toInt16(mSamples.data(), mBuffer.data(), mBuffer.size());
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
    mutable std::vector<int16_t> mBuffer;
    std::unique_ptr<SurroundSound> mSurround;
    SurroundSound::Output mOutput = SurroundSound::Output::kHeadphones;
    int32_t mSampleRate = 48000;
    bool mA2dp = false;
};

}  // namespace

BluetoothModule::BluetoothModule(std::unique_ptr<Configuration>&& config)
    // This device's audio policy has no SCO ports for the HAL to manage
    : ModuleBluetoothBase(std::move(config), false /*isScoManagedByAudio*/) {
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
