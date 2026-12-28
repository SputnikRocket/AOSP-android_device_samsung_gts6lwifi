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

/*
 * It works on spectra, in blocks of a hop (5.3 ms at 48 kHz) and frames of
 * two (sqrt-Hann windows). For each block:
 *
 *  1. In about 20 bands, as wide as the ear's, it follows the power of each
 *     channel and how alike they are. The strongest thing in a band is what
 *     the channels share, wherever it is between them; what is left without
 *     it is ambience (the principal components, as in Goodwin and Jot,
 *     "Primary-ambient signal decomposition and vector-based localization
 *     for spatial audio coding and enhancement", 2007). Of the first, what is
 *     as loud in both channels is in the middle, where voices are (Avendano
 *     and Jot, "A frequency-domain approach to multichannel upmix", 2004).
 *  2. It places the sides further out than they are, and the ambience beside
 *     and behind the listener, by what a head does to sound from there: later
 *     and duller at the far ear (Brown and Duda, "A structural model for
 *     binaural sound synthesis", 1998). For the tablet's speakers, it takes
 *     off what the head does to their own sound, as each ear hears both. The
 *     sum of the channels stays as it is, so that the middle keeps its sound.
 *     The tablet's four speakers are a pair at the top of the screen and one at
 *     the bottom, and all of them play all the time. The middle is as loud at
 *     both, so that it comes from the middle of the screen; the sides are a
 *     little louder at the top, and the ambience at the bottom, which is nearer
 *     to the listener with the tablet on a table. The ambience is also a little
 *     later there, so that it is around and not between the speakers. The lows
 *     are the same at both: one pair alone has little of them.
 *     That is for a tablet in any position. Given its pitch, it goes by where
 *     the listener is instead: lying flat, its bottom is nearer to them, by
 *     some centimetres. So that the middle stays in the middle for them, the
 *     nearer pair plays quieter and later, as loudspeakers at unequal distances
 *     are aligned. The ambience moves from the bottom, beneath the listener,
 *     to the top as the tablet is raised, where it is above the picture.
 *     A bed's front channels are taken apart in the same way; its centre is in
 *     the middle, and its surround is placed as the sides are. The front and
 *     the surround play at both pairs as well, but louder at their own.
 *  3. It lifts the middle at a voice's frequencies, when there is a voice.
 *  4. It moves the loudness (ITU-R BS.1770) part of the way to a target, and
 *     the spectrum part of the way to a recording's typical one, slowly.
 *  5. It keeps the peaks below full scale.
 */

#include "SurroundSound.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

using Complex = std::complex<float>;
constexpr float kPi = std::numbers::pi_v<float>;

// Where the sound is placed, from straight ahead
constexpr float kSideDegrees = 35;
constexpr float kAmbienceDegrees = 110;
// Where the tablet's speakers are, from a listener some 45 cm away
constexpr float kWideSpeakerDegrees = 14;
constexpr float kNarrowSpeakerDegrees = 9;
// The most the placement lifts the channels' difference, and the frequencies
// below which it leaves it alone: small speakers can't play it, and there
// is little to hear of a direction
constexpr float kMaxSideGain = 2.8f;
constexpr float kPlacedFromHz = 160;
constexpr float kPlacedFullyHz = 400;
// A direction is heard from the ears' differences in time up to about here,
// and above from those in level: the filters go over to plain gains, for the
// sides' difference, and for the ambience's sum and difference
constexpr float kPhaseToHz = 900;
constexpr float kLevelFromHz = 1800;
constexpr float kSideLevel = 1.35f;
constexpr float kAmbienceSumLevel = 0.7f;
constexpr float kAmbienceSideLevel = 1.2f;

// How loud each part is at the top and at the bottom of the screen, about as
// loud in all as from both pairs alike; and at the bottom, how many blocks
// later the ambience is
constexpr float kSidesTop = 1.1f;
constexpr float kSidesBottom = 0.9f;
constexpr float kAmbienceTop = 0.8f;
constexpr float kAmbienceBottom = 1.2f;
constexpr size_t kBottomDelay = 2;
// The same for the sides with the tablet facing the listener; the ambience has
// the two the other way around then
constexpr float kSidesFacing = 1;
// The listener, with a known pitch: how far away, and how far off the screen's
// middle, towards its bottom, as the tablet lies flat. Raised by as much, it
// faces them, and as it is raised further, they hold it so that it does.
constexpr float kListenerMetres = 0.45f;
constexpr float kFlatDegrees = 50;
constexpr float kSpeedOfSound = 343;
// How loud a bed's front and its surround are at their own end of the screen,
// and at the other one: as loud in all as from their own alone
constexpr float kBedOwnEnd = 0.87f;
constexpr float kBedOtherEnd = 0.5f;

// The loudness of the surround channels counts for more (ITU-R BS.1770)
constexpr float kSurroundWeight = 1.41f;

// The smoothing of the bands' analysis; an attack opens it
constexpr float kAnalysisSeconds = 0.06f;
// The middle: from how alike in level the channels are, to where all of it is
constexpr float kMiddleFrom = 0.60f;
constexpr float kMiddleTo = 0.96f;

// The loudness (LUFS): the target, about that of music services; and below
// what it is silence, whose loudness doesn't count
constexpr float kTargetLoudness = -16;
constexpr float kSilence = -60;
constexpr float kPause = 20;        // below the loudness so far: a pause,
constexpr float kPauseSeconds = 3;  // unless it lasts
constexpr float kMaxCutDb = 6;
constexpr float kLouderSeconds = 0.7f;
constexpr float kQuieterSeconds = 4;

constexpr float kToneSeconds = 6;
constexpr float kMaxToneDb = 3;

// The voice detector: speech goes quiet between its syllables, music less so
// (Scheirer and Slaney, "Construction and evaluation of a robust multifeature
// speech/music discriminator", 1997)
constexpr float kVoiceSeconds = 1;
constexpr float kSpeechOn = 0.6f;
constexpr float kSpeechOff = 0.35f;

constexpr float kPeakLimit = 0.98f;
constexpr float kLimiterReleaseSeconds = 0.15f;
constexpr float kFadeSeconds = 0.01f;

// std::complex's product looks for infinities, which there are none of here
Complex times(Complex a, Complex b) {
    return {a.real() * b.real() - a.imag() * b.imag(), a.real() * b.imag() + a.imag() * b.real()};
}

float dbToGain(float db) {
    return std::pow(10.0f, db / 20);
}

float powerToDb(float power) {
    return 10 * std::log10(std::max(power, 1e-12f));
}

// 0 below from, 1 above to, a smooth step between
float step(float x, float from, float to) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

float between(float from, float to, float share) {
    return from + (to - from) * share;
}

// How much of the old value a smoother keeps that is moved once a block
float keep(float seconds, size_t block, float sampleRate) {
    return std::exp(-static_cast<float>(block) / (sampleRate * seconds));
}

// What a head does to sound from a direction on its way to one ear, given the
// angle between the two (Brown and Duda's sphere: a delay, and a filter that
// lifts the high frequencies at the near ear and takes them off at the far)
Complex headResponse(float frequencyHz, float incidenceDegrees) {
    constexpr float kRadius = 0.0875f;
    constexpr float kAlphaMin = 0.1f;
    constexpr float kThetaMin = 150;
    const float theta = std::abs(incidenceDegrees);
    const float alpha =
            (1 + kAlphaMin / 2) + (1 - kAlphaMin / 2) * std::cos(theta / kThetaMin * kPi);
    const float w = frequencyHz * kPi * kRadius / kSpeedOfSound;  // omega / (2 omega0)
    const Complex shadow = Complex(1, alpha * w) / Complex(1, w);
    const float radians = theta * kPi / 180;
    const float delay =
            kRadius / kSpeedOfSound * (theta < 90 ? -std::cos(radians) : radians - kPi / 2);
    return shadow * std::polar(1.0f, -2 * kPi * frequencyHz * delay);
}

// Two sources, as far left as right, at the ears: how the ears' sum follows
// from the sources' sum, and their difference from the sources' difference
struct Pair {
    Complex sum, difference;
};

Pair pairAt(float frequencyHz, float degrees) {
    constexpr float kEarDegrees = 100;  // a little behind the head's middle
    const Complex near = headResponse(frequencyHz, kEarDegrees - degrees);
    const Complex far = headResponse(frequencyHz, kEarDegrees + degrees);
    return {near + far, near - far};
}

// numerator / denominator, but no larger than most
Complex boundedRatio(Complex numerator, Complex denominator, float most) {
    constexpr float kRegularization = 0.01f;
    const Complex ratio =
            numerator * std::conj(denominator) / (std::norm(denominator) + kRegularization);
    const float size = std::abs(ratio);
    return size > most ? ratio * (most / size) : ratio;
}

// The gain of a second-order section b, a at a frequency
float sectionGain(const std::array<double, 3>& b, const std::array<double, 3>& a, double w) {
    const std::complex<double> z = std::polar(1.0, -w);
    return static_cast<float>(
            std::abs((b[0] + b[1] * z + b[2] * z * z) / (a[0] + a[1] * z + a[2] * z * z)));
}

// ITU-R BS.1770's weighting: a head's shelf, then a high-pass filter. The
// recommendation gives the filters for 48 kHz; these are their analogue
// prototypes', for any rate.
float loudnessWeight(float frequencyHz, float sampleRate) {
    const double w = 2 * std::numbers::pi * frequencyHz / sampleRate;
    double k = std::tan(std::numbers::pi * 1681.974450955533 / sampleRate);
    double q = 0.7071752369554196;
    const double vh = std::pow(10.0, 3.999843853973347 / 20);
    const double vb = std::pow(vh, 0.4996667741545416);
    const float shelf =
            sectionGain({vh + vb * k / q + k * k, 2 * (k * k - vh), vh - vb * k / q + k * k},
                        {1 + k / q + k * k, 2 * (k * k - 1), 1 - k / q + k * k}, w);
    k = std::tan(std::numbers::pi * 38.13547087602444 / sampleRate);
    q = 0.5003270373238773;
    const float highPass =
            sectionGain({1, -2, 1}, {1 + k / q + k * k, 2 * (k * k - 1), 1 - k / q + k * k}, w);
    return shelf * shelf * highPass * highPass;
}

// A recording's typical spectrum, in dB per octave of bandwidth: it falls by
// about 2 dB an octave to 4 kHz, and faster above (after Pestana and others,
// "Spectral characteristics of popular commercial recordings", 2013)
float typicalSpectrumDb(float frequencyHz) {
    const float octaves = std::log2(std::max(frequencyHz, 60.0f) / 125);
    const float above = std::max(std::log2(frequencyHz / 4000), 0.0f);
    return -2 * std::max(octaves, 0.0f) + 1 * std::min(octaves, 0.0f) - 3 * above;
}

}  // namespace

SurroundSound::SurroundSound(float sampleRate, size_t inputChannels)
    : mSampleRate(sampleRate),
      mInputChannels(inputChannels == kBedChannelCount ? kBedChannelCount : kStereoChannelCount),
      mHop(sampleRate > 50000 ? 512 : 256),
      mFft(2 * mHop),
      mBinHz(sampleRate / static_cast<float>(2 * mHop)),
      mWindow(2 * mHop),
      mFrame(2 * mHop),
      mRe(mFft.bins()),
      mIm(mFft.bins()) {
    for (size_t n = 0; n < mWindow.size(); n++) {
        mWindow[n] = std::sin(kPi * (static_cast<float>(n) + 0.5f) / static_cast<float>(2 * mHop));
    }

    // About twenty bands, evenly spaced on the ear's scale of frequencies
    // (Glasberg and Moore's), at least a bin wide
    const size_t bins = mFft.bins();
    const auto toEar = [](float hz) { return 21.4f * std::log10(1 + 0.00437f * hz); };
    const auto fromEar = [](float ear) { return (std::pow(10.0f, ear / 21.4f) - 1) / 0.00437f; };
    const float width = toEar(20000) / 20;
    for (size_t first = 0; first < bins;) {
        const float next = fromEar(toEar((static_cast<float>(first) + 0.5f) * mBinHz) + width);
        size_t last = std::clamp(static_cast<size_t>(std::lround(next / mBinHz)), first + 1, bins);
        if (static_cast<float>(last) * mBinHz > 19000) last = bins;
        Band band = {};
        band.first = first;
        band.last = last;
        band.centreHz = std::max(static_cast<float>(first + last - 1) / 2, 0.5f) * mBinHz;
        band.octaves =
                std::log2(static_cast<float>(last) / std::max(static_cast<float>(first), 0.5f));
        mBands.push_back(band);
        first = last;
    }
    mBinBand.resize(bins);
    mBinFraction.resize(bins);
    mLoudnessWeight.resize(bins);
    mVoiceWeight.resize(bins);
    mApart.resize(bins);
    size_t b = 0;
    for (size_t k = 0; k < bins; k++) {
        const float hz = static_cast<float>(k) * mBinHz;
        while (b + 2 < mBands.size() && hz >= mBands[b + 1].centreHz) b++;
        mBinBand[k] = b;
        mBinFraction[k] = std::clamp(
                (hz - mBands[b].centreHz) / (mBands[b + 1].centreHz - mBands[b].centreHz), 0.0f,
                1.0f);
        // Of a one-sided spectrum: the bins between count twice
        const float sides = k == 0 || k == bins - 1 ? 1 : 2;
        mLoudnessWeight[k] = sides * loudnessWeight(hz, sampleRate);
        mVoiceWeight[k] = step(hz, 120, 300) * (1 - step(hz, 5000, 9000));
        mApart[k] = step(hz, kPlacedFromHz, kPlacedFullyHz);
    }

    for (auto& samples : mIn) samples.resize(2 * mHop);
    for (auto* channels : {&mOverlap, &mPending, &mOut}) {
        for (auto& samples : *channels) samples.resize(mHop);
    }
    for (Spectrum& spectrum : mSpectrum) spectrum.resize(bins);
    for (Spectrum& spectrum : mOutSpectrum) spectrum.resize(bins);
    for (auto* history : {&mAmbienceSums, &mAmbienceDifferences}) {
        for (Spectrum& spectrum : *history) spectrum.resize(bins);
    }
    mSideFilter.resize(bins);
    mAmbienceSideFilter.resize(bins);
    mAmbienceSumFilter.resize(bins);
    mVoiceLevels.resize(static_cast<size_t>(kVoiceSeconds * sampleRate / static_cast<float>(mHop)));
    makeFilters();
    reset();
}

void SurroundSound::reset() {
    for (auto& samples : mIn) std::fill(samples.begin(), samples.end(), 0.0f);
    for (auto* channels : {&mOverlap, &mPending, &mOut}) {
        for (auto& samples : *channels) std::fill(samples.begin(), samples.end(), 0.0f);
    }
    for (auto* history : {&mAmbienceSums, &mAmbienceDifferences}) {
        for (Spectrum& spectrum : *history) std::fill(spectrum.begin(), spectrum.end(), Complex());
    }
    for (Band& band : mBands) {
        band.left = band.right = band.centre = band.surround = 0;
        band.cross = {};
        band.fromLeft = band.fromRight = band.middle = 0;
        band.fromOther = {};
        band.longTermDb = typicalSpectrumDb(band.centreHz);
        band.toneDb = 0;
    }
    mFill = 0;
    mRunning = mEnabled;
    mMix = mEnabled ? 1 : 0;
    mFramesToSound = 0;
    mAmounts = targetAmounts();
    mPauseSeconds = kPauseSeconds;
    mMomentary = 0;
    mLoudnessDb = kTargetLoudness;
    mLevelGainDb = 0;
    mMiddleShare = 0;
    mVoiceIndex = mVoiceCount = 0;
    mSpeechEvidence = 0;
    mSpeechOn = false;
    mSpeech = 0;
    mLimiterGain = 1;
    mPendingNeed = 1;
}

void SurroundSound::setEnabled(bool enabled) {
    if (enabled && !mRunning) {
        // It starts from silence: only fade to it once it has the sound
        reset();
        mRunning = true;
        mMix = 0;
        mFramesToSound = latencyFrames();
    }
    mEnabled = enabled;
}

void SurroundSound::setOutput(Output output) {
    if (output != mOutput) {
        const size_t channels = outputChannels();
        mOutput = output;
        makeFilters();
        if (outputChannels() != channels) reset();
    }
}

void SurroundSound::setMode(Mode mode) {
    mMode = mode;
}

void SurroundSound::setContent(Content content, float gain) {
    mContent = content;
    mContentGain = std::clamp(gain, 0.001f, 1.0f);
}

SurroundSound::Amounts SurroundSound::targetAmounts() const {
    constexpr Amounts kMovie = {.width = 0.9f,
                                .ambienceDb = 5.5f,
                                .reflections = 0.35f,
                                .voiceDb = 3,
                                .duckDb = 1.5f,
                                .leveling = 0.6f,
                                .maxBoostDb = 9,
                                .tone = 0.15f};
    constexpr Amounts kMusic = {.width = 0.6f,
                                .ambienceDb = 3.5f,
                                .reflections = 0.12f,
                                .voiceDb = 0.5f,
                                .duckDb = 0,
                                .leveling = 0.3f,
                                .maxBoostDb = 5,
                                .tone = 0.35f};
    constexpr Amounts kVoice = {.width = 0,
                                .ambienceDb = -4,
                                .reflections = 0,
                                .voiceDb = 6,
                                .duckDb = 4,
                                .leveling = 0.75f,
                                .maxBoostDb = 12,
                                .tone = 0.15f};
    constexpr Amounts kMixed = {.width = 0.75f,
                                .ambienceDb = 4.5f,
                                .reflections = 0.22f,
                                .voiceDb = 3.5f,
                                .duckDb = 1.5f,
                                .leveling = 0.5f,
                                .maxBoostDb = 7,
                                .tone = 0.25f};
    Amounts amounts;
    // With other sound around it, a voice only stands out while there is one
    bool steered = false;
    switch (mMode) {
        case Mode::kMovie:
            amounts = kMovie;
            steered = true;
            break;
        case Mode::kMusic:
            amounts = kMusic;
            break;
        case Mode::kVoice:
            amounts = kVoice;
            break;
        case Mode::kAuto:
        default:
            amounts = mContent == Content::kMovie    ? kMovie
                      : mContent == Content::kMusic  ? kMusic
                      : mContent == Content::kSpeech ? kVoice
                                                     : kMixed;
            steered = mContent != Content::kSpeech && mContent != Content::kMusic;
            break;
    }
    if (steered) {
        amounts.voiceDb *= mSpeech;
        amounts.duckDb *= mSpeech;
    }
    if (isBed()) {
        // Its surround is loud enough: the front's ambience needs no lift
        amounts.ambienceDb = std::min(amounts.ambienceDb, 0.0f);
    }
    if (mOutput == Output::kPlain) {
        amounts.width = 0;
        amounts.ambienceDb = std::min(amounts.ambienceDb, 0.0f);
        amounts.reflections = 0;
    }
    amounts.ends = targetEnds();
    return amounts;
}

SurroundSound::Ends SurroundSound::targetEnds() const {
    Ends ends = {.sidesTop = kSidesTop,
                 .sidesBottom = kSidesBottom,
                 .ambienceTop = kAmbienceTop,
                 .ambienceBottom = kAmbienceBottom};
    if (!mPitchDegrees.has_value() || !isTablet()) {
        return ends;
    }
    // Past upright, the screen looks down, on a listener who lies: from there
    // to upside down it faces them, too
    const float pitch = *mPitchDegrees < -90 ? 180 : std::max(*mPitchDegrees, 0.0f);
    const float facing = step(pitch, 0, kFlatDegrees);
    ends.sidesTop = between(kSidesTop, kSidesFacing, facing);
    ends.sidesBottom = between(kSidesBottom, kSidesFacing, facing);
    ends.ambienceTop = between(kAmbienceTop, kAmbienceBottom, facing);
    ends.ambienceBottom = between(kAmbienceBottom, kAmbienceTop, facing);

    // The distances of the pairs from the listener, in relation to that of the
    // screen's middle. How far up a pair is on the screen is how far to the
    // side it is with the screen turned.
    const float up = std::tan(
            (mOutput == Output::kSpeakersWide ? kNarrowSpeakerDegrees : kWideSpeakerDegrees) * kPi /
            180);
    const float off = std::sin(kFlatDegrees * (1 - facing) * kPi / 180);
    const float top = std::sqrt(1 + up * up + 2 * up * off);
    const float bottom = std::sqrt(1 + up * up - 2 * up * off);
    // The sound of each falls with its distance. The power of both together
    // stays what it is without the gains.
    const float level = std::sqrt(1 + up * up);
    ends.gainTop = top / level;
    ends.gainBottom = bottom / level;
    ends.bottomLagSeconds = (top - bottom) * kListenerMetres / kSpeedOfSound;
    return ends;
}

// The filters that place the sides and the ambience: what a head does to
// sound from there, over what it does to the speakers' sound, which with
// headphones is nothing
void SurroundSound::makeFilters() {
    const bool speakers = isTablet();
    const float speakerDegrees =
            mOutput == Output::kSpeakersNarrow ? kNarrowSpeakerDegrees : kWideSpeakerDegrees;
    for (size_t k = 0; k < mSideFilter.size(); k++) {
        const float hz = static_cast<float>(k) * mBinHz;
        const Pair played = speakers ? pairAt(hz, speakerDegrees) : Pair{1, 1};
        const Pair sides = pairAt(hz, kSideDegrees);
        const Pair ambience = pairAt(hz, kAmbienceDegrees);
        const float placed = step(hz, kPlacedFromHz, kPlacedFullyHz);
        const float plain = step(hz, kPhaseToHz, kLevelFromHz);

        // The sum stays as it is: the difference is filtered in relation to it
        const Complex side = boundedRatio(sides.difference * played.sum,
                                          sides.sum * played.difference, kMaxSideGain);
        // Headphones only bring the sides in, as speakers in front would:
        // half of that is enough to take them out of the head
        const Complex near = Complex(1) + (side - Complex(1)) * (speakers ? placed : placed / 2);
        mSideFilter[k] = near + (Complex(speakers ? kSideLevel : 1) - near) * plain;

        // The ambience, without the phase of its sum, and about as loud as
        // it was: most of it is in the channels' difference
        const Complex sum = boundedRatio(ambience.sum, played.sum, kMaxSideGain);
        const Complex difference =
                boundedRatio(ambience.difference, played.difference, kMaxSideGain);
        const float sumSize = std::max(std::abs(sum), 1e-3f);
        const float power = 0.25f * std::norm(sum) + 0.75f * std::norm(difference);
        const float level = 1 / std::sqrt(std::max(power, 1e-3f));
        const float nearSum = 1 + (sumSize * level - 1) * placed;
        const Complex nearSide =
                Complex(1) + (difference * std::conj(sum) / sumSize * level - Complex(1)) * placed;
        mAmbienceSumFilter[k] = nearSum + (kAmbienceSumLevel - nearSum) * plain;
        mAmbienceSideFilter[k] = nearSide + (Complex(kAmbienceSideLevel) - nearSide) * plain;
    }
}

void SurroundSound::process(const float* in, float* out, size_t frameCount) {
    if (!mRunning) {
        return;
    }
    const float fade = 1 / (kFadeSeconds * mSampleRate);
    const size_t channelsOut = outputChannels();
    for (size_t i = 0; i < frameCount; i++, in += mInputChannels, out += channelsOut) {
        for (size_t c = 0; c < mInputChannels; c++) mIn[c][mHop + mFill] = in[c];
        for (size_t c = 0; c < channelsOut; c++) out[c] += (mOut[c][mFill] - out[c]) * mMix;
        if (mFramesToSound > 0) {
            mFramesToSound--;
        } else {
            mMix = std::clamp(mMix + (mEnabled ? fade : -fade), 0.0f, 1.0f);
        }
        if (++mFill == mHop) {
            mFill = 0;
            processBlock();
        }
    }
    if (!mEnabled && mMix == 0) {
        mRunning = false;
    }
}

void SurroundSound::processBlock() {
    for (size_t c = 0; c < mInputChannels; c++) {
        for (size_t n = 0; n < mFrame.size(); n++) mFrame[n] = mIn[c][n] * mWindow[n];
        mFft.forward(mFrame.data(), mRe.data(), mIm.data());
        for (size_t k = 0; k < mRe.size(); k++) mSpectrum[c][k] = {mRe[k], mIm[k]};
        std::copy(mIn[c].begin() + static_cast<ptrdiff_t>(mHop), mIn[c].end(), mIn[c].begin());
    }

    analyse();
    measureLoudness();
    classify();
    balanceTone();

    // Towards the mode's amounts, over some tenths of a second
    const Amounts target = targetAmounts();
    const float old = keep(0.2f, mHop, mSampleRate);
    const auto glide = [old](float& value, float to) { value = to + (value - to) * old; };
    glide(mAmounts.width, target.width);
    glide(mAmounts.ambienceDb, target.ambienceDb);
    glide(mAmounts.reflections, target.reflections);
    glide(mAmounts.voiceDb, target.voiceDb);
    glide(mAmounts.duckDb, target.duckDb);
    glide(mAmounts.leveling, target.leveling);
    glide(mAmounts.maxBoostDb, target.maxBoostDb);
    glide(mAmounts.tone, target.tone);
    glide(mAmounts.ends.sidesTop, target.ends.sidesTop);
    glide(mAmounts.ends.sidesBottom, target.ends.sidesBottom);
    glide(mAmounts.ends.ambienceTop, target.ends.ambienceTop);
    glide(mAmounts.ends.ambienceBottom, target.ends.ambienceBottom);
    glide(mAmounts.ends.gainTop, target.ends.gainTop);
    glide(mAmounts.ends.gainBottom, target.ends.gainBottom);
    glide(mAmounts.ends.bottomLagSeconds, target.ends.bottomLagSeconds);

    render();
    limit();
}

void SurroundSound::analyse() {
    const float old = keep(kAnalysisSeconds, mHop, mSampleRate);
    float middlePower = 0;
    float voicePower = 1e-9f;
    for (Band& band : mBands) {
        float left = 0;
        float right = 0;
        float crossRe = 0;
        float crossIm = 0;
        for (size_t k = band.first; k < band.last; k++) {
            const Complex l = mSpectrum[0][k];
            const Complex r = mSpectrum[1][k];
            left += l.real() * l.real() + l.imag() * l.imag();
            right += r.real() * r.real() + r.imag() * r.imag();
            crossRe += l.real() * r.real() + l.imag() * r.imag();
            crossIm += l.imag() * r.real() - l.real() * r.imag();
        }
        // Slowly, so that the shares are steady; but an attack, of twice the
        // power so far or more, counts at once, so that it isn't taken for
        // what was there before
        const float before = band.left + band.right;
        const float now = left + right;
        const float weight = std::max(1 - old, now > 0 ? 1 - 2 * before / now : 0.0f);
        band.left += (left - band.left) * weight;
        band.right += (right - band.right) * weight;
        band.cross += (Complex(crossRe, crossIm) - band.cross) * weight;

        // The principal components: the larger's power is (sum + rest) / 2,
        // the smaller's (sum - rest) / 2. Without the larger one, the
        // channels are what the smaller one gives them.
        const float sum = band.left + band.right;
        const float unequal = band.left - band.right;
        const float rest = std::sqrt(unequal * unequal + 4 * std::norm(band.cross));
        const float scale = 1 / ((sum + rest) / 2 + 1e-9f);
        band.fromLeft = band.right * scale;
        band.fromRight = band.left * scale;
        band.fromOther = band.cross * scale;
        const float alike = 2 * band.cross.real() / (rest + 1e-9f);
        band.middle = step(alike, kMiddleFrom, kMiddleTo);

        if (isBed()) {
            float centre = 0;
            float surround = 0;
            for (size_t k = band.first; k < band.last; k++) {
                centre += std::norm(mSpectrum[kBedCentre][k]);
                surround += std::norm(mSpectrum[kBedSurroundLeft][k]) +
                            std::norm(mSpectrum[kBedSurroundRight][k]);
            }
            band.centre += (centre - band.centre) * (1 - old);
            band.surround += (surround - band.surround) * (1 - old);
        }

        if (band.centreHz > 200 && band.centreHz < 5000) {
            middlePower += band.middle * rest + band.centre;
            voicePower += sum + band.centre + band.surround;
        }
    }
    const float share = std::clamp(middlePower / voicePower, 0.0f, 1.0f);
    mMiddleShare += (share - mMiddleShare) * (1 - keep(0.15f, mHop, mSampleRate));
}

void SurroundSound::measureLoudness() {
    float power = 0;
    const bool bed = isBed();
    for (size_t k = 0; k < mLoudnessWeight.size(); k++) {
        float bin = std::norm(mSpectrum[kBedLeft][k]) + std::norm(mSpectrum[kBedRight][k]);
        if (bed) {
            bin += std::norm(mSpectrum[kBedCentre][k]) +
                   (std::norm(mSpectrum[kBedSurroundLeft][k]) +
                    std::norm(mSpectrum[kBedSurroundRight][k])) *
                           kSurroundWeight;
        }
        power += mLoudnessWeight[k] * bin;
    }
    // Parseval's: the mean square, of a window whose squares sum to a hop
    const float size = static_cast<float>(2 * mHop);
    power /= size * static_cast<float>(mHop);
    mMomentary += (power - mMomentary) * (1 - keep(0.4f, mHop, mSampleRate));

    const float momentary = -0.691f + powerToDb(mMomentary / (mContentGain * mContentGain));
    const bool pause = momentary < mLoudnessDb - kPause;
    mPauseSeconds = pause ? mPauseSeconds + static_cast<float>(mHop) / mSampleRate : 0;
    if (momentary > kSilence && (!pause || mPauseSeconds > kPauseSeconds)) {
        const float seconds = momentary > mLoudnessDb ? kLouderSeconds : kQuieterSeconds;
        mLoudnessDb += (momentary - mLoudnessDb) * (1 - keep(seconds, mHop, mSampleRate));
    }
    mLevelGainDb = std::clamp((kTargetLoudness - mLoudnessDb) * mAmounts.leveling, -kMaxCutDb,
                              mAmounts.maxBoostDb);
}

void SurroundSound::classify() {
    // The level of the middle at a voice's frequencies: how much of the last
    // second is far below its average
    float power = 0;
    for (const Band& band : mBands) {
        if (band.centreHz > 250 && band.centreHz < 4000) {
            for (size_t k = band.first; k < band.last; k++) {
                Complex middle = mSpectrum[kBedLeft][k] + mSpectrum[kBedRight][k];
                if (isBed()) middle += mSpectrum[kBedCentre][k] * (2 * kHalfPower);
                power += std::norm(middle);
            }
        }
    }
    const float level = std::sqrt(power) / mContentGain;
    mVoiceLevels[mVoiceIndex] = level;
    mVoiceIndex = (mVoiceIndex + 1) % mVoiceLevels.size();
    mVoiceCount = std::min(mVoiceCount + 1, mVoiceLevels.size());
    if (mVoiceCount < mVoiceLevels.size() / 2) {
        return;
    }
    float mean = 0;
    for (size_t i = 0; i < mVoiceCount; i++) mean += mVoiceLevels[i];
    mean /= static_cast<float>(mVoiceCount);
    size_t quiet = 0;
    for (size_t i = 0; i < mVoiceCount; i++) quiet += mVoiceLevels[i] < mean / 2 ? 1 : 0;
    const float quietShare = static_cast<float>(quiet) / static_cast<float>(mVoiceCount);

    // Both that and something in the middle; steadied, with different
    // thresholds on the way up and down, so that it doesn't flutter
    float evidence = step(quietShare, 0.15f, 0.40f) * step(mMiddleShare, 0.25f, 0.6f);
    if (mean < 1e-3f) evidence = 0;
    mSpeechEvidence += (evidence - mSpeechEvidence) * (1 - keep(0.8f, mHop, mSampleRate));
    if (mSpeechEvidence > kSpeechOn) mSpeechOn = true;
    if (mSpeechEvidence < kSpeechOff) mSpeechOn = false;
    mSpeech += ((mSpeechOn ? 1.0f : 0.0f) - mSpeech) * (1 - keep(0.4f, mHop, mSampleRate));
}

void SurroundSound::balanceTone() {
    const float momentary = -0.691f + powerToDb(mMomentary / (mContentGain * mContentGain));
    if (momentary > kSilence) {
        const float weight = 1 - keep(kToneSeconds, mHop, mSampleRate);
        for (Band& band : mBands) {
            const float power = band.left + band.right + band.centre + band.surround;
            const float db = powerToDb(power / band.octaves);
            band.longTermDb += (db - band.longTermDb) * weight;
        }
    }
    // How far each band is from the typical spectrum, apart from the level
    float mean = 0;
    size_t count = 0;
    for (const Band& band : mBands) {
        if (band.centreHz > 100 && band.centreHz < 9000) {
            mean += typicalSpectrumDb(band.centreHz) - band.longTermDb;
            count++;
        }
    }
    mean /= static_cast<float>(std::max<size_t>(count, 1));
    for (Band& band : mBands) {
        const float away = typicalSpectrumDb(band.centreHz) - band.longTermDb - mean;
        const bool counts = band.centreHz > 90 && band.centreHz < 14000;
        const float db = counts ? std::clamp(away * mAmounts.tone, -kMaxToneDb, kMaxToneDb) : 0;
        band.toneDb += (db - band.toneDb) * (1 - keep(0.5f, mHop, mSampleRate));
    }
}

void SurroundSound::render() {
    const float level = dbToGain(mLevelGainDb);
    const float ambienceGain = dbToGain(mAmounts.ambienceDb);
    const float voiceGain = dbToGain(mAmounts.voiceDb);
    // The rest makes way for the middle as far as that is what there is
    const float duckGain = dbToGain(-mAmounts.duckDb * step(mMiddleShare, 0.2f, 0.7f));

    struct BandGains {
        float fromLeft, fromRight, middle, tone;
        Complex fromOther;
        // The ambience's sum, with a sign, and difference: some blocks ago
        const Complex* laterSum;
        const Complex* laterDifference;
        float sign;
    };
    const auto ago = [this](size_t blocks) {
        return (mHistoryIndex + kHistory - blocks) % kHistory;
    };
    std::array<BandGains, 32> gains;
    for (size_t b = 0; b < mBands.size(); b++) {
        const Band& band = mBands[b];
        // The reflections of each band come at a time of their own, 16 to
        // 37 ms later: a room's, rather than an echo
        const size_t then = ago(3 + (b * 5 + 2) % (kHistory - 3));
        gains[b] = {band.fromLeft,
                    band.fromRight,
                    band.middle,
                    dbToGain(band.toneDb),
                    band.fromOther,
                    mAmbienceSums[then].data(),
                    mAmbienceDifferences[then].data(),
                    b % 2 == 0 ? 1.0f : -1.0f};
    }

    const bool bed = isBed();
    const bool tablet = isTablet();
    const float width = mAmounts.width;
    const Ends& ends = mAmounts.ends;
    // The bottom's lag, as a phase that grows from bin to bin
    const Complex lagPerBin = std::polar(1.0f, -2 * kPi * mBinHz * ends.bottomLagSeconds);
    Complex lag = 1;
    Complex* const sumsNow = mAmbienceSums[mHistoryIndex].data();
    Complex* const differencesNow = mAmbienceDifferences[mHistoryIndex].data();
    const Complex* const sumsAtBottom = mAmbienceSums[ago(kBottomDelay)].data();
    const Complex* const differencesAtBottom = mAmbienceDifferences[ago(kBottomDelay)].data();
    for (size_t k = 0; k < mSideFilter.size(); k++) {
        const BandGains& g0 = gains[mBinBand[k]];
        const BandGains& g1 = gains[mBinBand[k] + 1];
        const float t = mBinFraction[k];
        const float fromLeft = g0.fromLeft + (g1.fromLeft - g0.fromLeft) * t;
        const float fromRight = g0.fromRight + (g1.fromRight - g0.fromRight) * t;
        const Complex fromOther = g0.fromOther + (g1.fromOther - g0.fromOther) * t;
        const float middleShare = g0.middle + (g1.middle - g0.middle) * t;
        const float tone = g0.tone + (g1.tone - g0.tone) * t;

        // The top and the bottom of the screen are apart but for the lows
        const float apart = tablet ? mApart[k] : 0;
        const float placed = apart * width;
        // A bed's front is only at the top without this: as loud from both
        const float front = bed ? between(1, kHalfPower, apart) : 1;

        const Complex left = mSpectrum[kBedLeft][k];
        const Complex right = mSpectrum[kBedRight][k];
        const Complex leftAmbience = left * fromLeft - times(fromOther, right);
        const Complex rightAmbience = right * fromRight - times(std::conj(fromOther), left);
        const Complex leftRest = left - leftAmbience;
        const Complex rightRest = right - rightAmbience;
        Complex middle = (leftRest + rightRest) * (middleShare / 2);
        const Complex sidesSum = (leftRest + rightRest) * 0.5f - middle;
        const Complex sidesDifference = (leftRest - rightRest) * 0.5f;
        const Complex ambienceSum = (leftAmbience + rightAmbience) * 0.5f;
        const Complex ambienceDifference = (leftAmbience - rightAmbience) * 0.5f;
        middle *= front;
        Complex surroundSum, surroundDifference;
        if (bed) {
            middle += mSpectrum[kBedCentre][k] * kHalfPower;
            const Complex surroundLeft = mSpectrum[kBedSurroundLeft][k];
            const Complex surroundRight = mSpectrum[kBedSurroundRight][k];
            surroundSum = (surroundLeft + surroundRight) * 0.5f;
            surroundDifference = (surroundLeft - surroundRight) * 0.5f;
        }

        sumsNow[k] = ambienceSum;
        differencesNow[k] = ambienceDifference;
        const Complex reflections =
                (g0.laterDifference[k] + g0.laterSum[k] * g0.sign) * (mAmounts.reflections * front);

        const float voice = mVoiceWeight[k];
        const float middleGain = 1 + (voiceGain - 1) * voice;
        const float restGain = 1 + (duckGain - 1) * voice;
        const Complex sideFilter = Complex(1) + (mSideFilter[k] - Complex(1)) * width;
        const Complex ambienceFilter = Complex(1) + (mAmbienceSideFilter[k] - Complex(1)) * width;
        const float ambienceSumFilter = 1 + (mAmbienceSumFilter[k] - 1) * width;
        const float gain = level * tone;

        // One pair of channels, with so much of each part
        const auto pair = [&](Spectrum& pairLeft, Spectrum& pairRight, float sides, Complex ambSum,
                              Complex ambDifference, float surround, Complex aligned) {
            const Complex placedSum = sidesSum * sides + surroundSum * surround;
            const Complex placedDifference =
                    sidesDifference * sides + surroundDifference * surround;
            const Complex sum =
                    middle * middleGain + (placedSum + ambSum * ambienceSumFilter) * restGain;
            const Complex difference = (times(placedDifference, sideFilter) +
                                        times(ambDifference + reflections, ambienceFilter)) *
                                       restGain;
            pairLeft[k] = times(sum + difference, aligned) * gain;
            pairRight[k] = times(sum - difference, aligned) * gain;
        };
        if (!tablet) {
            pair(mOutSpectrum[0], mOutSpectrum[1], 1, ambienceSum * ambienceGain,
                 ambienceDifference * ambienceGain, 1, 1);
            continue;
        }
        const float ownEnd = between(1, kBedOwnEnd, apart);
        const float otherEnd = between(1, kBedOtherEnd, apart);
        const float sidesTop = bed ? ownEnd : between(1, ends.sidesTop, placed);
        const float sidesBottom = bed ? otherEnd : between(1, ends.sidesBottom, placed);
        const float top = between(1, ends.ambienceTop, placed) * ambienceGain * front;
        const float bottom = between(1, ends.ambienceBottom, placed) * ambienceGain * front;
        const Complex sumLater = sumsAtBottom[k];
        const Complex differenceLater = differencesAtBottom[k];
        pair(mOutSpectrum[kTopLeft], mOutSpectrum[kTopRight], sidesTop, ambienceSum * top,
             ambienceDifference * top, otherEnd, between(1, ends.gainTop, apart));
        pair(mOutSpectrum[kBottomLeft], mOutSpectrum[kBottomRight], sidesBottom,
             (ambienceSum + (sumLater - ambienceSum) * placed) * bottom,
             (ambienceDifference + (differenceLater - ambienceDifference) * placed) * bottom,
             ownEnd, lag * between(1, ends.gainBottom, apart));
        lag = times(lag, lagPerBin);
    }
    mHistoryIndex = (mHistoryIndex + 1) % kHistory;
}

// Back to samples, and through the limiter: each block's gain goes in a line
// from one boundary to the next, at each of which it is what both blocks
// beside it need, or less; hence the block it is late
void SurroundSound::limit() {
    float peak = 0;
    const size_t channels = outputChannels();
    for (size_t c = 0; c < channels; c++) {
        for (size_t k = 0; k < mRe.size(); k++) {
            mRe[k] = mOutSpectrum[c][k].real();
            mIm[k] = mOutSpectrum[c][k].imag();
        }
        mIm.front() = 0;
        mIm.back() = 0;
        mFft.inverse(mRe.data(), mIm.data(), mFrame.data());
        // mOut takes what the limiter plays now, mPending what comes next
        std::swap(mOut[c], mPending[c]);
        for (size_t n = 0; n < mHop; n++) {
            const float sample = mOverlap[c][n] + mFrame[n] * mWindow[n];
            mPending[c][n] = sample;
            peak = std::max(peak, std::abs(sample));
            mOverlap[c][n] = mFrame[mHop + n] * mWindow[mHop + n];
        }
    }
    const float need = peak > kPeakLimit ? kPeakLimit / peak : 1;
    const float released = 1 + (mLimiterGain - 1) * keep(kLimiterReleaseSeconds, mHop, mSampleRate);
    const float next = std::min({released, mPendingNeed, need});
    const float slope = (next - mLimiterGain) / static_cast<float>(mHop);
    for (size_t c = 0; c < channels; c++) {
        for (size_t n = 0; n < mHop; n++) {
            mOut[c][n] *= mLimiterGain + slope * static_cast<float>(n);
        }
    }
    mLimiterGain = next;
    mPendingNeed = need;
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
