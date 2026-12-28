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
#include <optional>
#include <vector>

#include "ChannelBed.h"
#include "SpeakerDsp.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

// Surround sound from stereo, for the speakers and for headphones: it takes
// the stereo apart into what is in its middle, what is at its sides and the
// ambience, places them around the listener, brings voices out, and evens out
// the loudness and the tone. The tablet's four speakers get a channel each.
// It takes a bed as well, whose centre and surround have a place already.
// SurroundSound.cpp says how.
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

    // From stereo, or from a bed (kBedChannelCount)
    explicit SurroundSound(float sampleRate, size_t inputChannels = kStereoChannelCount);

    // From the next frames on, on the thread that calls process()
    void setEnabled(bool enabled);
    void setOutput(Output output);
    void setMode(Mode mode);
    // The gain is the volume that is already in the sound: its loudness is
    // evened out as if at full volume, so that the volume stays the user's
    void setContent(Content content, float gain);
    // How far the tablet is raised from lying on its back, by the top of the
    // screen: 90 degrees upright (ScreenPitch.h). The tablet's speakers then
    // make up for where that puts them. Without it, they play as if it didn't
    // matter.
    void setPitch(std::optional<float> degrees) { mPitchDegrees = degrees; }

    // The corners of the screen for the tablet's speakers, stereo for others
    size_t outputChannels() const { return isTablet() ? kCornerCount : kStereoChannelCount; }

    // Interleaved frames, of the channels in and outputChannels() out. What is
    // out has the sound as it is without this, and keeps it while this is off;
    // what this makes of it is latencyFrames() behind. Turning it on or off
    // fades within some milliseconds. With stereo in and out, both can be the
    // same.
    void process(const float* in, float* out, size_t frameCount);
    bool isRunning() const { return mRunning; }
    size_t latencyFrames() const { return mRunning ? 3 * mHop : 0; }
    void reset();

    // For tests
    float levelGainDb() const { return mLevelGainDb; }
    float speechScore() const { return mSpeech; }

  private:
    // How loud the sides and the ambience are at the top and at the bottom of
    // the screen, for the tablet's speakers; and for both ends to be as loud
    // and as early at the listener as each other, a gain for each, and by how
    // much the bottom is later
    struct Ends {
        float sidesTop = 1, sidesBottom = 1;
        float ambienceTop = 1, ambienceBottom = 1;
        float gainTop = 1, gainBottom = 1;
        float bottomLagSeconds = 0;
    };

    // How much of each: they glide from one mode's to the next one's
    struct Amounts {
        float width = 0;        // of the sides' placement, 0 to 1
        float ambienceDb = 0;   // the ambience's gain
        float reflections = 0;  // the ambience's later copies, as a factor
        float voiceDb = 0;      // the middle's gain, at a voice's frequencies
        float duckDb = 0;       // off the rest, while there is a voice
        float leveling = 0;     // of the distance to the target loudness
        float maxBoostDb = 0;   // the most the leveling adds
        float tone = 0;         // of the distance to a typical spectrum
        Ends ends = {};
    };

    using Spectrum = std::vector<std::complex<float>>;

    struct Band {
        size_t first, last;  // its bins, last excluded
        float centreHz;
        float octaves;
        // Smoothed: both channels' power, and their cross spectrum; and the
        // power of a bed's centre, and of its surround
        float left = 0, right = 0;
        float centre = 0, surround = 0;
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

    bool isTablet() const {
        return mOutput == Output::kSpeakersWide || mOutput == Output::kSpeakersNarrow;
    }
    bool isBed() const { return mInputChannels == kBedChannelCount; }

    Amounts targetAmounts() const;
    Ends targetEnds() const;
    void makeFilters();
    void processBlock();
    void analyse();
    void measureLoudness();
    void classify();
    void balanceTone();
    void render();
    void limit();

    const float mSampleRate;
    const size_t mInputChannels;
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
    std::vector<float> mApart;  // how far the screen's top and bottom differ

    bool mEnabled = false;
    bool mRunning = false;
    float mMix = 0;             // of the processed sound, while it fades
    size_t mFramesToSound = 0;  // of silence left in it, after it is turned on
    Output mOutput = Output::kHeadphones;
    Mode mMode = Mode::kAuto;
    Content mContent = Content::kUnknown;
    float mContentGain = 1;
    std::optional<float> mPitchDegrees;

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

    std::array<std::vector<float>, kBedChannelCount> mIn;  // a frame: the last two hops
    std::array<std::vector<float>, kCornerCount> mOverlap;
    std::array<std::vector<float>, kCornerCount> mPending;  // the limiter's, a hop late
    std::array<std::vector<float>, kCornerCount> mOut;
    size_t mFill = 0;
    std::vector<float> mFrame, mRe, mIm;
    std::array<Spectrum, kBedChannelCount> mSpectrum;
    std::array<Spectrum, kCornerCount> mOutSpectrum;
    // The ambience's last spectra, for its reflections and for the bottom of
    // the screen
    static constexpr size_t kHistory = 8;
    std::array<Spectrum, kHistory> mAmbienceSums;
    std::array<Spectrum, kHistory> mAmbienceDifferences;
    size_t mHistoryIndex = 0;
    float mLimiterGain = 1;
    float mPendingNeed = 1;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
