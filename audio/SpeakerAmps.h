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

#include <array>
#include <atomic>
#include <mutex>
#include <thread>

#include "SpeakerCalibration.h"

struct mixer;

namespace aidl::android::hardware::audio::core::gts6lwifi {

// The sound card's controls for the speakers: the ADSP's routes from their
// playback streams (SoundCard.h) to their TDM port, and their four CS35L41
// amplifiers.
//
// The amplifiers' DSPs run Cirrus's speaker protection, as on stock: it
// limits the speakers' temperature and excursion from a model of each one,
// calibrated at the factory. Its firmware and tuning are stock's, from the
// vendor partition (as cirrus/cs35l41-dsp1-spk-prot-samsung-gts6lwifi.wmfw
// and .bin in /vendor/firmware), and the calibration is on the EFS
// partition, mounted read-only. The DSPs load the firmware when the HAL
// starts, in the background, and the speakers play through them from the
// next stream on, at stock's gain. Until then, or without the firmware, the
// amplifiers play the TDM slots directly, unprotected, at a 17 dB lower
// gain.
//
// The HAL also gives the amplifiers stock's other settings when it starts:
// a 0.5 ms ramp on volume changes, the noise gates, and the brownout
// protection, which turns their volume down while their supply is low, where
// the kernel has its controls.
class SpeakerAmps {
  public:
    SpeakerAmps();
    ~SpeakerAmps();

    SpeakerAmps(const SpeakerAmps&) = delete;
    SpeakerAmps& operator=(const SpeakerAmps&) = delete;

    // Before a stream opens the speakers' PCM: the route to the speakers,
    // through the DSPs once they run the protection
    void route(const char* routeControl);

    // Once the stream's PCM is prepared, which runs the DSPs: their
    // calibration, as stock writes it each time they start. Logs how the
    // protection takes it, the first time only, as the sound waits for it.
    void calibrate();

    // Before the stream closes the PCM, while the DSPs still run: logs how
    // the protection has been doing on each speaker during the stream, and
    // clears the firmware's log of it for the next stream, as stock does
    void report();

    static constexpr size_t kAmpCount = 4;

  private:
    void loadProtection();
    void logStatus(const char* when);  // with mLock held

    std::mutex mLock;  // for the mixer and mThroughDsp
    struct mixer* mMixer = nullptr;
    bool mThroughDsp = false;  // the amplifiers play through their DSPs
    bool mClearsLog = true;    // report() clears the protection's log
    bool mLogsStart = true;    // calibrate() logs the protection's status

    std::array<SpeakerCalibration, kAmpCount> mCalibration;  // set before mLoaded
    std::atomic<bool> mLoaded = false;                       // the DSPs run the protection
    std::thread mLoader;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
