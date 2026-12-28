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

#define LOG_TAG "AHAL_StreamInHotword"

#include "StreamInHotword.h"

#include <cstring>
#include <utility>

#include <android-base/logging.h>
#include <audio_utils/clock.h>
#include <unistd.h>

using aidl::android::hardware::audio::common::SinkMetadata;
using aidl::android::media::audio::common::AudioChannelLayout;
using aidl::android::media::audio::common::AudioFormatDescription;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::MicrophoneInfo;
using aidl::android::media::audio::common::PcmType;

namespace aidl::android::hardware::audio::core::gts6lwifi {

StreamInHotword::StreamInHotword(StreamContext&& context, const SinkMetadata& sinkMetadata,
                                 const std::vector<MicrophoneInfo>& microphones,
                                 std::shared_ptr<HotwordDsp> dsp)
    : StreamIn(std::move(context), microphones),
      StreamCommonImpl(&mContextInstance, sinkMetadata),
      mDsp(std::move(dsp)) {}

StreamInHotword::~StreamInHotword() {
    cleanupWorker();
}

::android::status_t StreamInHotword::init(DriverCallbackInterface* /*callback*/) {
    // The audio policy configuration's only format for it
    if (getContext().getFormat() !=
                AudioFormatDescription{.type = AudioFormatType::PCM, .pcm = PcmType::INT_16_BIT} ||
        getContext().getChannelLayout() != AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                                                   AudioChannelLayout::LAYOUT_MONO) ||
        getContext().getSampleRate() != HotwordDsp::kSampleRate) {
        LOG(ERROR) << __func__ << ": unsupported configuration";
        return ::android::NO_INIT;
    }
    return ::android::OK;
}

::android::status_t StreamInHotword::drain(StreamDescriptor::DrainMode) {
    return ::android::OK;
}

::android::status_t StreamInHotword::flush() {
    return ::android::OK;
}

::android::status_t StreamInHotword::pause() {
    return ::android::OK;
}

::android::status_t StreamInHotword::standby() {
    shutdown();
    return ::android::OK;
}

::android::status_t StreamInHotword::start() {
    if (!mReads) mReads = mDsp->openCapture();
    if (!mReads) LOG(WARNING) << __func__ << ": nothing was heard";
    return ::android::OK;
}

// The DSP has the past ready, so this returns faster than real time until it
// has caught up. Silence, in real time, once there is nothing more to read.
::android::status_t StreamInHotword::transfer(void* buffer, size_t frameCount,
                                              size_t* actualFrameCount, int32_t* latencyMs) {
    const size_t size = frameCount * getContext().getFrameSize();
    const size_t read = mReads ? mDsp->readCapture(buffer, size) : 0;
    if (read < size) {
        std::memset(static_cast<uint8_t*>(buffer) + read, 0, size - read);
        usleep(static_cast<useconds_t>(frameCount * MICROS_PER_SECOND / HotwordDsp::kSampleRate));
    }
    *actualFrameCount = frameCount;
    *latencyMs = StreamDescriptor::LATENCY_UNKNOWN;
    return ::android::OK;
}

void StreamInHotword::shutdown() {
    if (mReads) mDsp->closeCapture();
    mReads = false;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
