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

#define LOG_TAG "AHAL_SpeakerAmps"

#include "SpeakerAmps.h"

#include <sys/stat.h>

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <tinyalsa/mixer.h>

namespace aidl::android::hardware::audio::core::gts6lwifi {
namespace {

constexpr unsigned int kCard = 0;
constexpr char kControlDevice[] = "/dev/snd/controlC0";

// Each amplifier's controls are prefixed with its name, as the device tree
// names them (sound-name-prefix). Samsung's calibration files are suffixed
// by the amplifier's I2C address: 0x40 (RR) "_r", 0x41 (RL) none, 0x42 (FR)
// "_br", 0x43 (FL) "_b".
struct Amp {
    const char* prefix;
    const char* calibrationSuffix;
};
constexpr std::array<Amp, SpeakerAmps::kAmpCount> kAmps = {{
        {"FL", "_b"},
        {"FR", "_br"},
        {"RL", ""},
        {"RR", "_r"},
}};

// Samsung's /efs
constexpr char kCalibrationDir[] = "/mnt/vendor/sec_efs/cirrus/";

// The protection firmware's coefficients: the DSP's ("DSP1"), its firmware
// type's ("Protection") and its algorithm's (CSPL, 0xcd)
constexpr char kCoefficientPrefix[] = "DSP1 Protection cd ";

// The amplifiers' gain with the protection: stock's speaker path's (AMP PCM
// Gain 17, Analog PCM Volume on mainline: 17.5 dB), which stock's tuning of
// the protection goes with. Without the protection they keep the default,
// 0.5 dB.
constexpr int kProtectedGain = 17;
constexpr int kDefaultGain = 0;

// Stock's speaker path's digital volume: 0 dB, the default
constexpr int kDigitalVolume = 817;

// Stock's other settings for the amplifiers, from its mixer paths: a soft
// ramp on volume changes, and the brownout protection (VPBR), which turns
// their volume down while their supply is low
struct Setting {
    const char* name;
    const char* value;
};
constexpr Setting kSoftRamp = {"PCM Soft Ramp", ".5ms"};
constexpr std::array<Setting, 7> kBrownout = {{
        {"VPBR Release Rate", "5ms"},
        {"VPBR Wait", "10ms"},
        {"VPBR Attack Rate", "2.5us"},
        {"VPBR Attack Volume", "1dB"},
        {"VPBR Max Attenuation", "2"},
        {"VPBR Threshold 1", "2.687"},  // volts
        {"VPBR Enable", "Enabled"},
}};

// Stock's settings for the noise gates, from its device tree: one for the
// amplifier, and one for each output of its DSP. They turn it down to nothing
// when it has nothing to play, which saves power and takes the hiss away.
constexpr std::array<Setting, 9> kNoiseGates = {{
        {"HW Noise Gate Delay", "2"},
        {"HW Noise Gate Threshold", "6"},
        {"HW Noise Gate Enable", "63"},  // the parts to turn off, as a mask: all
        {"Aux Noise Gate CH1 Entry Delay", "2"},
        {"Aux Noise Gate CH1 Threshold", "6"},
        {"Aux Noise Gate CH1 Switch", "1"},
        {"Aux Noise Gate CH2 Entry Delay", "2"},
        {"Aux Noise Gate CH2 Threshold", "6"},
        {"Aux Noise Gate CH2 Switch", "1"},
}};

std::string control(const Amp& amp, const std::string& name) {
    return std::string(amp.prefix) + " " + name;
}

struct mixer_ctl* find(struct mixer* mixer, const std::string& name) {
    struct mixer_ctl* ctl = mixer_get_ctl_by_name(mixer, name.c_str());
    if (ctl == nullptr) LOG(ERROR) << "no control " << name;
    return ctl;
}

bool setValue(struct mixer* mixer, const std::string& name, int value) {
    struct mixer_ctl* ctl = find(mixer, name);
    if (ctl == nullptr) return false;
    if (mixer_ctl_set_value(ctl, 0, value) != 0) {
        PLOG(ERROR) << "cannot set " << name << " to " << value;
        return false;
    }
    return true;
}

bool setEnum(struct mixer* mixer, const std::string& name, const char* value) {
    struct mixer_ctl* ctl = find(mixer, name);
    if (ctl == nullptr) return false;
    if (mixer_ctl_set_enum_by_string(ctl, value) != 0) {
        PLOG(ERROR) << "cannot set " << name << " to " << value;
        return false;
    }
    return true;
}

std::optional<uint32_t> getWord(struct mixer* mixer, const std::string& name) {
    struct mixer_ctl* ctl = find(mixer, name);
    if (ctl == nullptr) return std::nullopt;
    std::array<uint8_t, 4> word;
    if (mixer_ctl_get_num_values(ctl) != word.size() ||
        mixer_ctl_get_array(ctl, word.data(), word.size()) != 0) {
        PLOG(ERROR) << "cannot read " << name;
        return std::nullopt;
    }
    return fromDspWord(word);
}

bool setWord(struct mixer* mixer, const std::string& name, uint32_t value) {
    struct mixer_ctl* ctl = find(mixer, name);
    if (ctl == nullptr) return false;
    const auto word = toDspWord(value);
    if (mixer_ctl_set_array(ctl, word.data(), word.size()) != 0) {
        PLOG(ERROR) << "cannot set " << name << " to " << value;
        return false;
    }
    return true;
}

std::optional<uint32_t> readCalibrationValue(const std::string& file, uint32_t max) {
    const std::string path = kCalibrationDir + file;
    std::string content;
    if (!::android::base::ReadFileToString(path, &content)) {
        PLOG(WARNING) << "cannot read " << path;
        return std::nullopt;
    }
    const auto value = parseCalibrationValue(content, max);
    if (!value) LOG(WARNING) << "invalid calibration in " << path;
    return value;
}

// As stock: the defaults unless both values are there. The temperature is
// the same for all four (temp_cal).
SpeakerCalibration readCalibration(const Amp& amp, const std::optional<uint32_t>& ambient) {
    const auto rdc = readCalibrationValue(std::string("rdc_cal") + amp.calibrationSuffix, kMaxRdc);
    if (!rdc || !ambient) {
        LOG(WARNING) << amp.prefix << ": no calibration, using stock's defaults";
        return kDefaultSpeakerCalibration;
    }
    LOG(INFO) << amp.prefix << ": resistance " << *rdc << ", at " << *ambient << " degrees";
    return {.rdc = *rdc, .ambient = *ambient};
}

bool set(struct mixer* mixer, const Amp& amp, const Setting& setting) {
    const std::string name = control(amp, setting.name);
    struct mixer_ctl* ctl = find(mixer, name);
    if (ctl == nullptr) return false;
    int ret;
    if (mixer_ctl_get_type(ctl) == MIXER_CTL_TYPE_ENUM) {
        ret = mixer_ctl_set_enum_by_string(ctl, setting.value);
    } else {
        int value;
        ret = ::android::base::ParseInt(setting.value, &value) ? mixer_ctl_set_value(ctl, 0, value)
                                                               : -1;
    }
    if (ret != 0) {
        PLOG(ERROR) << "cannot set " << name << " to " << setting.value;
        return false;
    }
    return true;
}

void applyStockSettings(struct mixer* mixer) {
    // Kernels without the amplifiers' brownout controls don't have them
    const bool brownout =
            mixer_get_ctl_by_name(mixer, control(kAmps[0], kBrownout[0].name).c_str()) != nullptr;
    if (!brownout) LOG(WARNING) << "no brownout controls on the amplifiers: an older kernel";

    for (const Amp& amp : kAmps) {
        set(mixer, amp, kSoftRamp);
        setValue(mixer, control(amp, "Digital PCM Volume"), kDigitalVolume);
        for (const Setting& setting : kNoiseGates) set(mixer, amp, setting);
        if (!brownout) continue;
        for (const Setting& setting : kBrownout) set(mixer, amp, setting);
    }
}

// Whether each DSP has the firmware's controls
bool hasProtection(struct mixer* mixer) {
    mixer_add_new_ctls(mixer);
    for (const Amp& amp : kAmps) {
        const std::string name = control(amp, std::string(kCoefficientPrefix) + "CAL_R");
        if (mixer_get_ctl_by_name(mixer, name.c_str()) == nullptr) return false;
    }
    return true;
}

}  // namespace

SpeakerAmps::SpeakerAmps() {
    std::lock_guard<std::mutex> lock(mLock);
    openMixer();
    closeMixer();
}

SpeakerAmps::~SpeakerAmps() {
    if (mLoader.joinable()) mLoader.join();
    closeMixer();
}

// static
SpeakerAmps::CardId SpeakerAmps::currentCard() {
    struct stat info;
    if (stat(kControlDevice, &info) != 0) return {};
    return {.inode = info.st_ino, .seconds = info.st_mtim.tv_sec};
}

void SpeakerAmps::openMixer() {
    const CardId card = currentCard();
    if (mMixer != nullptr && card == mCard) return;
    closeMixer();  // another stream's, of a card that is gone
    mMixer = mixer_open(kCard);
    if (mMixer == nullptr) {
        LOG(ERROR) << "cannot open the sound card's mixer (card " << kCard << ")";
        return;
    }
    if (card == mCard) return;

    // A new card, at the kernel's defaults
    mCard = card;
    if (mLoader.joinable()) mLoader.join();
    mLoaded = false;
    mThroughDsp = false;
    mLogsStart = true;
    applyStockSettings(mMixer);
    mLoader = std::thread([this] { loadProtection(); });
}

void SpeakerAmps::closeMixer() {
    if (mMixer != nullptr) mixer_close(mMixer);
    mMixer = nullptr;
}

// On a mixer of its own, so that streams don't wait for it. Preloading a
// DSP returns once its firmware is loaded; the driver adds the firmware's
// controls right after, from a work queue.
void SpeakerAmps::loadProtection() {
    const auto ambient = readCalibrationValue("temp_cal", kMaxAmbient);
    for (size_t i = 0; i < kAmps.size(); i++) mCalibration[i] = readCalibration(kAmps[i], ambient);

    struct mixer* mixer = mixer_open(kCard);
    if (mixer == nullptr) {
        LOG(ERROR) << "cannot open the sound card's mixer (card " << kCard << ")";
        return;
    }

    bool loaded = true;
    for (const Amp& amp : kAmps) {
        if (!setEnum(mixer, control(amp, "DSP1 Firmware"), "Protection") ||
            !setValue(mixer, control(amp, "DSP1 Preload Switch"), 1)) {
            loaded = false;
            break;
        }
    }
    if (loaded) {
        constexpr auto kPoll = std::chrono::milliseconds(100);
        constexpr int kPolls = 50;
        int polls = 0;
        while (!hasProtection(mixer) && ++polls < kPolls) std::this_thread::sleep_for(kPoll);
        loaded = polls < kPolls;
    }

    if (!loaded) {
        LOG(WARNING) << "no speaker protection (cirrus/cs35l41-dsp1-spk-prot-samsung-gts6lwifi"
                        ".wmfw and .bin, from extract-files.sh): the speakers play unprotected";
        for (const Amp& amp : kAmps) {
            if (mixer_get_ctl_by_name(mixer, control(amp, "DSP1 Preload Switch").c_str())) {
                setValue(mixer, control(amp, "DSP1 Preload Switch"), 0);
            }
        }
        mixer_close(mixer);
        return;
    }
    mixer_close(mixer);
    mLoaded = true;
    LOG(INFO) << "speaker protection loaded";
}

void SpeakerAmps::acquire(const char* routeControl) {
    std::lock_guard<std::mutex> lock(mLock);
    mStreams++;
    openMixer();
    if (mMixer == nullptr) return;

    // The ADSP's route from the stream's PCM to the speakers' TDM port
    setValue(mMixer, routeControl, 1);

    if (!mLoaded || mThroughDsp) return;
    mixer_add_new_ctls(mMixer);  // the firmware's, if it was open before them

    // Each DSP takes its amplifier's slot on both inputs, as on stock
    bool ok = true;
    for (const Amp& amp : kAmps) {
        ok = ok && setEnum(mMixer, control(amp, "DSP RX1 Source"), "ASPRX1") &&
             setEnum(mMixer, control(amp, "DSP RX2 Source"), "ASPRX1");
    }
    for (const Amp& amp : kAmps) {
        ok = ok && setEnum(mMixer, control(amp, "PCM Source"), "DSP") &&
             setValue(mMixer, control(amp, "Analog PCM Volume"), kProtectedGain);
    }
    if (!ok) {
        LOG(ERROR) << "cannot route the speakers through their DSPs: playing unprotected";
        for (const Amp& amp : kAmps) {
            setEnum(mMixer, control(amp, "PCM Source"), "ASP");
            setValue(mMixer, control(amp, "Analog PCM Volume"), kDefaultGain);
        }
        mLoaded = false;
        return;
    }
    mThroughDsp = true;
    LOG(INFO) << "speakers protected";
}

// The coefficients are volatile: the DSP has to run, so the PCM has to be
// prepared, and the amplifiers on
void SpeakerAmps::calibrate() {
    std::lock_guard<std::mutex> lock(mLock);
    if (mMixer == nullptr || !mThroughDsp) return;

    for (size_t i = 0; i < kAmps.size(); i++) {
        for (const auto& [name, value] : calibrationCoefficients(mCalibration[i])) {
            setWord(mMixer, control(kAmps[i], std::string(kCoefficientPrefix) + name), value);
        }
    }
    if (mLogsStart) logStatus("calibrated");
    mLogsStart = false;
}

// The status coefficients are volatile too
void SpeakerAmps::report() {
    std::lock_guard<std::mutex> lock(mLock);
    if (mMixer == nullptr || !mThroughDsp) return;

    logStatus("stream done");

    // As stock (cirrus-bd.c): the big data log starts again with each
    // stream, so each report covers one. If the firmware's controls don't
    // let it, the log covers every stream since the DSPs started.
    if (!mClearsLog) return;
    for (const Amp& amp : kAmps) {
        for (const StatusCoefficient& coefficient : kStatusCoefficients) {
            if (!std::string_view(coefficient.name).starts_with("BDLOG_")) continue;
            if (!setWord(mMixer, control(amp, std::string(kCoefficientPrefix) + coefficient.name),
                         0)) {
                LOG(WARNING) << "cannot clear the protection's log: each report covers every "
                                "stream since the DSPs started";
                mClearsLog = false;
                return;
            }
        }
    }
}

void SpeakerAmps::release() {
    std::lock_guard<std::mutex> lock(mLock);
    if (--mStreams == 0) closeMixer();
}

void SpeakerAmps::logStatus(const char* when) {
    for (const Amp& amp : kAmps) {
        ProtectionStatus status;
        for (size_t i = 0; i < kStatusCoefficients.size(); i++) {
            status[i] = getWord(mMixer, control(amp, std::string(kCoefficientPrefix) +
                                                             kStatusCoefficients[i].name));
        }
        LOG(INFO) << amp.prefix << ", " << when << ": " << describeStatus(status);
    }
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
