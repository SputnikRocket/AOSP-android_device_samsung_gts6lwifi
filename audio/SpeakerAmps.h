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

#include <sys/types.h>

#include <array>
#include <atomic>
#include <ctime>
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
// the kernel has its controls. All of this is done again for a new sound card,
// which there is after the ADSP restarted.
class SpeakerAmps {
  public:
    SpeakerAmps();
    ~SpeakerAmps();

    SpeakerAmps(const SpeakerAmps&) = delete;
    SpeakerAmps& operator=(const SpeakerAmps&) = delete;

    // Before a stream opens the speakers' PCM: the route to the speakers,
    // through the DSPs once they run the protection. The stream has the sound
    // card's controls until it calls release().
    void acquire(const char* routeControl);

    // Once the stream's PCM is prepared, which runs the DSPs: their
    // calibration, as stock writes it each time they start. Logs how the
    // protection takes it, the first time only, as the sound waits for it.
    void calibrate();

    // Before the stream closes the PCM, while the DSPs still run: logs how
    // the protection has been doing on each speaker during the stream, and
    // clears the firmware's log of it for the next stream, as stock does
    void report();

    // Once the stream has closed the PCM, or couldn't open it. Nothing may
    // keep the controls open without a stream: the kernel can't take the sound
    // card down before, as it does when the ADSP restarts, and the ADSP waits
    // for it.
    void release();

    static constexpr size_t kAmpCount = 4;

  private:
    // Tells a sound card from the one before the ADSP restarted: when its
    // control device was made, and the device's inode
    struct CardId {
        ino_t inode = 0;
        time_t seconds = 0;
        bool operator==(const CardId&) const = default;
    };
    static CardId currentCard();

    void loadProtection();
    // With mLock held:
    void openMixer();
    void closeMixer();
    void logStatus(const char* when);

    std::mutex mLock;                // for the rest, but what the loader has
    struct mixer* mMixer = nullptr;  // open while streams have it
    CardId mCard;                    // the card that has the settings
    int mStreams = 0;
    bool mThroughDsp = false;  // the amplifiers play through their DSPs
    bool mClearsLog = true;    // report() clears the protection's log
    bool mLogsStart = true;    // calibrate() logs the protection's status

    std::array<SpeakerCalibration, kAmpCount> mCalibration;  // set before mLoaded
    std::atomic<bool> mLoaded = false;                       // the DSPs run the protection
    std::thread mLoader;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
