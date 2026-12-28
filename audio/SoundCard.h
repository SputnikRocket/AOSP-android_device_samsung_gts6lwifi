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
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <optional>

#include <audio_utils/clock.h>
#include <tinyalsa/pcm.h>

namespace aidl::android::hardware::audio::core::gts6lwifi {

// The sound card's periods, for the speakers and the microphones: 20 ms at
// 48 kHz. AudioFlinger mixes, and reads, a period at a time
// (PrimaryModule.cpp), so the ADSP's interrupt at the end of each wakes the
// stream once, 50 times a second. Two of them: one plays, or records, while
// Android fills, or reads, the other.
inline constexpr unsigned int kPeriodFrames = 960;
inline constexpr unsigned int kPeriodCount = 2;

// The sound card's last PCM, the ADSP's MultiMedia8 stream: the ADSP has no
// other left, so a display's direct output (StreamOutDisplayPort.h) and
// recordings in high resolution (StreamInMics.h) share it. Only one of them
// can have it at a time, its route included, which is one for both directions.
class SharedPcm {
  public:
    static constexpr unsigned int kDevice = 12;

    bool acquire() { return !mTaken.exchange(true); }
    void release() { mTaken = false; }

  private:
    std::atomic<bool> mTaken = false;
};

// The periods of the streams with higher rates as well: of 10 to 30 ms. The
// ADSP's hold 64 KiB, which 7.1 at 192 kHz has in 10 ms.
constexpr unsigned int periodFramesAt(int sampleRate) {
    return sampleRate > 48000 ? 2 * kPeriodFrames : kPeriodFrames;
}

// The ADSP takes periods in steps of 10 ms. The kernel rounds others up, and
// gives a larger buffer than asked for: a stop threshold for the smaller one
// then stops the PCM as soon as it starts.
inline constexpr unsigned int kPeriodStepFrames = 480;

// When the kernel stops a playback stream: never, as no more than the whole
// buffer can be free. One that runs empty is silent until the next write, and
// plays on: the ADSP only plays whole periods that were written. Stopped, it
// would have to be prepared again, with the amplifiers, for a longer gap.
constexpr unsigned int stopThreshold(unsigned int periodFrames, unsigned int periodCount) {
    return periodFrames * periodCount + 1;
}

// When the sound card plays the first of the frames that were just written, or
// has recorded the last of those just read (CLOCK_MONOTONIC); none if it isn't
// running yet
inline std::optional<int64_t> playbackTimeNs(struct pcm* pcm, size_t frameCount, int sampleRate) {
    unsigned int avail;
    struct timespec timestamp;
    if (pcm_get_htimestamp(pcm, &avail, &timestamp) != 0) return std::nullopt;
    const int64_t queued = static_cast<int64_t>(pcm_get_buffer_size(pcm)) - avail;
    return audio_utils_ns_from_timespec(&timestamp) +
           (queued - static_cast<int64_t>(frameCount)) * NANOS_PER_SECOND / sampleRate;
}

inline std::optional<int64_t> captureTimeNs(struct pcm* pcm, int sampleRate) {
    unsigned int avail;
    struct timespec timestamp;
    if (pcm_get_htimestamp(pcm, &avail, &timestamp) != 0) return std::nullopt;
    return audio_utils_ns_from_timespec(&timestamp) -
           static_cast<int64_t>(avail) * NANOS_PER_SECOND / sampleRate;
}

// When a stream without its PCM tries to open it again. The sound card goes
// with the ADSP when that restarts, and comes back with it a few seconds later:
// until then, the stream plays nothing, or records silence, in real time.
class PcmRetry {
  public:
    // The PCM is gone, or didn't open
    void schedule() { mAt = std::chrono::steady_clock::now() + kInterval; }
    bool isDue() const { return std::chrono::steady_clock::now() >= mAt; }

  private:
    static constexpr std::chrono::seconds kInterval{1};
    std::chrono::steady_clock::time_point mAt;
};

// The speakers' three playback streams, three of the ADSP's, which it mixes
// into the speakers' TDM port: the primary output's, with 10 ms periods, for
// the low-latency tracks AudioFlinger's fast mixer plays; the deep buffer
// output's, with the periods above, for media, which wakes the processor
// less; and the multichannel output's, as the last, for one app's sound with
// more channels than stereo. Three periods for the first, as one
// is short to mix and tune the next in.
struct SpeakerPcm {
    unsigned int device;       // the sound card's PCM
    const char* routeControl;  // the ADSP's route from it to the speakers
    unsigned int periodFrames;
    unsigned int periodCount;
    unsigned int startFrames;  // written before it plays
    bool surround;             // with the surround sound, which takes 16 ms
    bool direct;               // one app's sound, unmixed: the volume is left to do
};

inline constexpr SpeakerPcm kSpeakerPcmFast = {
        .device = 0,
        .routeControl = "SEC_TDM_RX_0 Audio Mixer MultiMedia1",
        .periodFrames = 480,
        .periodCount = 3,
        .startFrames = 480,
        .surround = false,
        .direct = false,
};

inline constexpr SpeakerPcm kSpeakerPcmDeep = {
        .device = 3,
        .routeControl = "SEC_TDM_RX_0 Audio Mixer MultiMedia4",
        .periodFrames = kPeriodFrames,
        .periodCount = kPeriodCount,
        .startFrames = kPeriodFrames * kPeriodCount / 2,
        .surround = true,
        .direct = false,
};

inline constexpr SpeakerPcm kSpeakerPcmMultichannel = {
        .device = 5,
        .routeControl = "SEC_TDM_RX_0 Audio Mixer MultiMedia6",
        .periodFrames = kPeriodFrames,
        .periodCount = kPeriodCount,
        .startFrames = kPeriodFrames * kPeriodCount / 2,
        .surround = true,
        .direct = true,
};

static_assert(kPeriodFrames % kPeriodStepFrames == 0);
static_assert(kSpeakerPcmFast.periodFrames % kPeriodStepFrames == 0);
static_assert(kSpeakerPcmDeep.periodFrames % kPeriodStepFrames == 0);
static_assert(kSpeakerPcmMultichannel.periodFrames % kPeriodStepFrames == 0);

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
