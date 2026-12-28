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

#include <mutex>

namespace aidl::android::hardware::audio::core::gts6lwifi {

class CardMixer;

// The codec's input gains, as stock's mixer paths set them
struct MicGains {
    int analog;   // dB, 0 to 31
    int digital;  // 0.5 dB steps from -64 dB: 128 is 0 dB
};

// The microphones' settings in the codec, which recordings through the
// ADSP share with the codec's own DSP, as it listens for a hotword
// (HotwordDsp.h). A recording has its own, and shares them with a second one
// at the same time; between recordings, the DSP has stock's.
class MicInput {
  public:
    void startRecording(CardMixer& mixer, const MicGains& gains);
    void stopRecording();
    void startListening(CardMixer& mixer);
    void stopListening();

  private:
    std::mutex mLock;
    int mRecordings = 0;
    bool mListens = false;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
