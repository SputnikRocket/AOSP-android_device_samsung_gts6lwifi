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
#define LOG_TAG "AHAL_SurroundControl"

#include "SurroundControl.h"

#include <string_view>

#include <aidl/android/media/audio/common/AudioContentType.h>
#include <aidl/android/media/audio/common/AudioUsage.h>

using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::media::audio::common::AudioContentType;
using aidl::android::media::audio::common::AudioUsage;

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// Off unless "1", the second for sound with more channels than stereo, the third
// to follow the tablet's pitch; and "auto" (also for what isn't known), "movie",
// "music" or "voice". SoundSettingsActivity.java sets them.
constexpr char kEnabledProperty[] = "persist.sys.gts6lwifi.surround";
constexpr char kMultichannelProperty[] = "persist.sys.gts6lwifi.surround_multichannel";
constexpr char kPitchProperty[] = "persist.sys.gts6lwifi.surround_pitch";
constexpr char kModeProperty[] = "persist.sys.gts6lwifi.surround_mode";

SurroundSound::Mode modeFor(std::string_view name) {
    if (name == "movie") return SurroundSound::Mode::kMovie;
    if (name == "music") return SurroundSound::Mode::kMusic;
    if (name == "voice") return SurroundSound::Mode::kVoice;
    return SurroundSound::Mode::kAuto;
}

SurroundSound::Content contentFor(AudioUsage usage, AudioContentType type) {
    if (usage == AudioUsage::GAME) {
        return SurroundSound::Content::kUnknown;  // some of everything
    }
    switch (type) {
        case AudioContentType::MOVIE:
            return SurroundSound::Content::kMovie;
        case AudioContentType::MUSIC:
            return SurroundSound::Content::kMusic;
        case AudioContentType::SPEECH:
            return SurroundSound::Content::kSpeech;
        default:
            return SurroundSound::Content::kUnknown;
    }
}

}  // namespace

SurroundControl::SurroundControl(bool multichannel)
    : mMultichannel(multichannel),
      mEnabledProperty(std::string(kEnabledProperty)),
      mMultichannelProperty(std::string(kMultichannelProperty)),
      mModeProperty(std::string(kModeProperty)),
      mPitchProperty(std::string(kPitchProperty)) {}

bool SurroundControl::isOn(::android::base::CachedProperty& property) {
    return std::string_view(property.Get()) == "1";
}

bool SurroundControl::isEnabled() {
    return isOn(mEnabledProperty) && (!mMultichannel || isOn(mMultichannelProperty));
}

bool SurroundControl::followsPitch() {
    return isEnabled() && isOn(mPitchProperty);
}

// The loudest track is what is heard: its volume is in the sound already.
// With no tracks, the last one's stays.
void SurroundControl::setTracks(const SourceMetadata& metadata) {
    float gain = 0;
    for (const auto& track : metadata.tracks) {
        if (track.gain > gain) {
            gain = track.gain;
            mContent.store(contentFor(track.usage, track.contentType), std::memory_order_relaxed);
        }
    }
    if (gain > 0) {
        mGain.store(gain, std::memory_order_relaxed);
    }
}

void SurroundControl::apply(SurroundSound& surround) {
    surround.setMode(modeFor(mModeProperty.Get()));
    surround.setContent(mContent.load(std::memory_order_relaxed),
                        mGain.load(std::memory_order_relaxed));
    surround.setEnabled(isEnabled());
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
