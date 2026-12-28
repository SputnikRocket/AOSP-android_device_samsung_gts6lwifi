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

#include "MicInput.h"

#include "CardMixer.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// Stock's gains while nothing records: 15 dB, and 20 dB more digitally
constexpr MicGains kListeningGains = {.analog = 15, .digital = 168};

// Stock's sampling clocks: the lower one saves power
constexpr char kRecordingOsr[] = "3.072MHz";
constexpr char kListeningOsr[] = "1.536MHz";

void configure(CardMixer& mixer, const char* osr, const MicGains& gains) {
    mixer.setEnum("IN1 OSR", osr);
    mixer.setValue("IN1L HPF Switch", 1);
    mixer.setValue("IN1R HPF Switch", 1);
    mixer.setEnum("IN HPF Cutoff Frequency", "40Hz");
    mixer.setEnum("Input Ramp Up", "8ms/6dB");
    mixer.setValue("IN1L Volume", gains.analog);
    mixer.setValue("IN1R Volume", gains.analog);
    mixer.setValue("IN1L Digital Volume", gains.digital);
    mixer.setValue("IN1R Digital Volume", gains.digital);
}

void configureListening(CardMixer& mixer) {
    // The microphones', which the kernel leaves at the last recording's
    mixer.setEnum("Sample Rate 1", "48kHz");
    configure(mixer, kListeningOsr, kListeningGains);
}

}  // namespace

void MicInput::startRecording(CardMixer& mixer, const MicGains& gains) {
    std::lock_guard l(mLock);
    if (mRecordings++ == 0) configure(mixer, kRecordingOsr, gains);
}

void MicInput::stopRecording() {
    std::lock_guard l(mLock);
    if (--mRecordings == 0 && mListens) {
        CardMixer mixer;
        configureListening(mixer);
    }
}

void MicInput::startListening(CardMixer& mixer) {
    std::lock_guard l(mLock);
    mListens = true;
    if (mRecordings == 0) configureListening(mixer);
}

void MicInput::stopListening() {
    std::lock_guard l(mLock);
    mListens = false;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
