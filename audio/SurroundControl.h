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
#pragma once

#include <atomic>

#include <aidl/android/hardware/audio/common/SourceMetadata.h>
#include <android-base/properties.h>

#include "SurroundSound.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

// What one output's surround sound follows: the user's settings (the tablet's
// settings app, settings/, keeps them in system properties), and what
// AudioFlinger says of the tracks it mixes.
class SurroundControl {
  public:
    // Sound with more channels than stereo has a setting of its own, besides
    explicit SurroundControl(bool multichannel = false);

    // AudioFlinger gives the tracks with each change; on any thread
    void setTracks(const ::aidl::android::hardware::audio::common::SourceMetadata& metadata);
    // Before each piece of sound, on the thread that processes it
    void apply(SurroundSound& surround);
    // Whether the tablet's speakers are to follow its pitch
    bool followsPitch();

  private:
    static bool isOn(::android::base::CachedProperty& property);
    bool isEnabled();

    const bool mMultichannel;
    ::android::base::CachedProperty mEnabledProperty;
    ::android::base::CachedProperty mMultichannelProperty;
    ::android::base::CachedProperty mModeProperty;
    ::android::base::CachedProperty mPitchProperty;
    std::atomic<SurroundSound::Content> mContent = SurroundSound::Content::kUnknown;
    std::atomic<float> mGain = 1;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
