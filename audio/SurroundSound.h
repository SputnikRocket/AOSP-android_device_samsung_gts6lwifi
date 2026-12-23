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
#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "SpeakerDsp.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

// Surround sound from stereo, for the speakers and for headphones: it takes
// the stereo apart into what is in its middle, what is at its sides and the
// ambience, places them around the listener, brings voices out, and evens out
// the loudness and the tone. SurroundSound.cpp says how.
class SurroundSound {
  public:
    // What plays the sound
    enum class Output {
        kHeadphones,
        kSpeakersWide,    // the tablet's, to the left and right of a wide screen
        kSpeakersNarrow,  // the same with the tablet upright
        kPlain,           // other speakers: nothing placed around the listener
    };
    enum class Mode { kAuto, kMovie, kMusic, kVoice };
    // What the app says it plays, for kAuto
    enum class Content { kUnknown, kMovie, kMusic, kSpeech };

    explicit SurroundSound(float sampleRate);

    // From the next frames on, on the thread that calls process()
    void setEnabled(bool enabled);
    void setOutput(Output output);
    void setMode(Mode mode);
    // The gain is the volume that is already in the sound: its loudness is
    // evened out as if at full volume, so that the volume stays the user's
    void setContent(Content content, float gain);

    // Interleaved stereo, in place: the frames out are latencyFrames() behind
    // the frames in. Turning it on or off fades within some milliseconds.
    void process(int16_t* frames, size_t frameCount);
    size_t latencyFrames() const { return mRunning ? 3 * mHop : 0; }
    void reset();

    // For tests
    float levelGainDb() const { return mLevelGainDb; }
    float speechScore() const { return mSpeech; }

  private:
    // How much of each: they glide from one mode's to the next one's
    struct Amounts {
        float width = 0;         // of the sides' placement, 0 to 1
        float ambienceDb = 0;    // the ambience's gain
        float reflections = 0;   // the ambience's later copies, as a factor
        float voiceDb = 0;       // the middle's gain, at a voice's frequencies
        float duckDb = 0;        // off the rest, while there is a voice
        float leveling = 0;      // of the distance to the target loudness
        float maxBoostDb = 0;    // the most the leveling adds
        float tone = 0;          // of the distance to a typical spectrum
    };

    using Spectrum = std::vector<std::complex<float>>;

    struct Band {
        size_t first, last;  // its bins, last excluded
        float centreHz;
        float octaves;
        // Smoothed: both channels' power, and their cross spectrum
        float left = 0, right = 0;
        std::complex<float> cross;
        // The analysis: the ambience of a channel is so much of it, less so
        // much of the other one; and the share of the rest that is in the
        // middle
        float fromLeft = 0, fromRight = 0;
        std::complex<float> fromOther;
        float middle = 0;
        float longTermDb = 0;
        float toneDb = 0;
    };

    Amounts targetAmounts() const;
    void makeFilters();
    void processBlock();
    void analyse();
    void measureLoudness();
    void classify();
    void balanceTone();
    void render();
    void limit();

    const float mSampleRate;
    const size_t mHop;
    const RealFft mFft;
    const float mBinHz;
    std::vector<float> mWindow;
    std::vector<Band> mBands;
    // For each bin, the band before it, and how far it is to the next one
    std::vector<size_t> mBinBand;
    std::vector<float> mBinFraction;
    std::vector<float> mLoudnessWeight;  // ITU-R BS.1770's, on power
    std::vector<float> mVoiceWeight;

    bool mEnabled = false;
    bool mRunning = false;
    float mMix = 0;  // of the processed sound, while it fades
    Output mOutput = Output::kHeadphones;
    Mode mMode = Mode::kAuto;
    Content mContent = Content::kUnknown;
    float mContentGain = 1;

    // The placement's filters, for the difference of the channels, and for
    // the sum of the ambience, which has no phase
    Spectrum mSideFilter;
    Spectrum mAmbienceSideFilter;
    std::vector<float> mAmbienceSumFilter;

    Amounts mAmounts;
    float mPauseSeconds = 0;
    float mMomentary = 0;
    float mLoudnessDb = 0;
    float mLevelGainDb = 0;
    float mMiddleShare = 0;
    // The voice detector: the last second's levels of a voice's bands
    std::vector<float> mVoiceLevels;
    size_t mVoiceIndex = 0;
    size_t mVoiceCount = 0;
    float mSpeechEvidence = 0;
    bool mSpeechOn = false;
    float mSpeech = 0;

    std::array<std::vector<float>, 2> mIn;       // a frame: the last two hops
    std::array<std::vector<float>, 2> mOverlap;
    std::array<std::vector<float>, 2> mPending;  // the limiter's, a hop late
    std::array<std::vector<float>, 2> mOut;
    size_t mFill = 0;
    std::vector<float> mFrame, mRe, mIm;
    std::array<Spectrum, 2> mSpectrum;
    // The ambience's last spectra, its difference and sum mixed, for its
    // reflections
    static constexpr size_t kHistory = 8;
    std::array<Spectrum, kHistory> mHistory;
    size_t mHistoryIndex = 0;
    float mLimiterGain = 1;
    float mPendingNeed = 1;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
