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
 * The tablet's vibrator is a linear resonant actuator, behind a driver chip
 * that takes a PWM: at 50% duty cycle the motor is still, and the further
 * the duty cycle is from 50%, the stronger it vibrates. The kernel's
 * pwm-vibrator driver sets the duty cycle to the rumble effect's magnitude
 * (over 0xffff), so the magnitude here is under 0x8000: below 50%, as
 * Samsung's driver drives it, from 50% down to 26.5% (its normal strength,
 * 47% of the way to 0%), or 15% for short effects (its overdrive, 70%).
 */

#define LOG_TAG "VibratorGts6lwifi"

#include "Vibrator.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

#include <android-base/logging.h>

namespace aidl::android::hardware::vibrator {

namespace {

using std::chrono::milliseconds;
using std::chrono::steady_clock;

constexpr float kNormalStrength = 0.47f;     // Samsung's strength_default
constexpr float kOverdriveStrength = 0.70f;  // Samsung's strength_od
constexpr float kOverdrive = kOverdriveStrength / kNormalStrength;

// The effects: short pulses, overdriven, as Samsung's driver does for them
constexpr int32_t kTickMs = 12;
constexpr int32_t kClickMs = 20;
constexpr int32_t kHeavyClickMs = 30;
constexpr int32_t kDoubleClickPauseMs = 80;

bool hasRumble(int fd) {
    unsigned long ffBits[(FF_MAX + 1 + 8 * sizeof(unsigned long) - 1) /
                         (8 * sizeof(unsigned long))] = {};

    if (ioctl(fd, EVIOCGBIT(EV_FF, sizeof(ffBits)), ffBits) < 0) return false;
    return ffBits[FF_RUMBLE / (8 * sizeof(unsigned long))] &
           (1UL << (FF_RUMBLE % (8 * sizeof(unsigned long))));
}

struct DirCloser {
    void operator()(DIR* dir) const { closedir(dir); }
};

// The first input device with a rumble effect: pwm-vibrator's
::android::base::unique_fd openVibrator() {
    std::unique_ptr<DIR, DirCloser> dir(opendir("/dev/input"));

    if (!dir) {
        PLOG(ERROR) << "Cannot list /dev/input";
        return {};
    }
    while (dirent* entry = readdir(dir.get())) {
        const std::string name = entry->d_name;

        if (name.rfind("event", 0) != 0) continue;

        ::android::base::unique_fd fd(open(("/dev/input/" + name).c_str(), O_RDWR | O_CLOEXEC));
        if (fd.ok() && hasRumble(fd.get())) {
            char deviceName[64] = {};
            ioctl(fd.get(), EVIOCGNAME(sizeof(deviceName) - 1), deviceName);
            LOG(INFO) << "Vibrator: " << deviceName << " (" << name << ")";
            return fd;
        }
    }
    LOG(ERROR) << "No vibrator: no input device with a rumble effect";
    return {};
}

// The rumble's magnitude, for a strength from 0 (still) up
uint16_t magnitude(float strength) {
    const float departure = std::min(strength * kNormalStrength, kOverdriveStrength);

    return static_cast<uint16_t>(std::lround(0x8000 * (1.0f - departure)));
}

float effectStrength(EffectStrength strength) {
    switch (strength) {
        case EffectStrength::LIGHT:
            return 0.6f;
        case EffectStrength::MEDIUM:
            return 0.8f;
        case EffectStrength::STRONG:
        default:
            return 1.0f;
    }
}

ndk::ScopedAStatus unsupported() {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

}  // namespace

Vibrator::Vibrator() : mFd(openVibrator()), mWorker(&Vibrator::worker, this) {}

Vibrator::~Vibrator() {
    {
        std::lock_guard<std::mutex> lock(mLock);
        mQuit = true;
        mGeneration++;
    }
    mCondition.notify_all();
    mWorker.join();
}

// Starts a rumble, replacing the one playing; with mLock held
bool Vibrator::rumble(int32_t durationMs, float strength) {
    ff_effect effect = {};

    effect.type = FF_RUMBLE;
    effect.id = mEffectId;
    effect.u.rumble.strong_magnitude = magnitude(strength);
    effect.replay.length = static_cast<uint16_t>(std::clamp(durationMs, 1, 0xffff));
    if (ioctl(mFd.get(), EVIOCSFF, &effect) < 0) {
        PLOG(ERROR) << "Cannot set up the vibration";
        return false;
    }
    mEffectId = effect.id;

    input_event play = {};
    play.type = EV_FF;
    play.code = static_cast<uint16_t>(mEffectId);
    play.value = 1;
    if (write(mFd.get(), &play, sizeof(play)) != sizeof(play)) {
        PLOG(ERROR) << "Cannot start the vibration";
        return false;
    }
    return true;
}

// With mLock held
void Vibrator::stop() {
    if (mEffectId < 0) return;

    input_event stop = {};
    stop.type = EV_FF;
    stop.code = static_cast<uint16_t>(mEffectId);
    stop.value = 0;
    if (write(mFd.get(), &stop, sizeof(stop)) != sizeof(stop))
        PLOG(ERROR) << "Cannot stop the vibration";
}

// Plays each vibration's pulses; a new one, or off(), interrupts it
void Vibrator::worker() {
    std::unique_lock<std::mutex> lock(mLock);
    uint64_t played = mGeneration;

    while (!mQuit) {
        mCondition.wait(lock, [&] { return mQuit || mGeneration != played; });
        if (mQuit) break;

        const uint64_t generation = played = mGeneration;
        const std::vector<Pulse> pulses = mPulses;
        const std::shared_ptr<IVibratorCallback> callback = mCallback;
        bool interrupted = false;

        for (const Pulse& pulse : pulses) {
            const auto start = steady_clock::now();

            if (pulse.durationMs > 0) {
                mPulseUsesAmplitude = pulse.strength < 0;
                mPulseEnd = start + milliseconds(pulse.durationMs);
                rumble(pulse.durationMs, mPulseUsesAmplitude ? mAmplitude : pulse.strength);
            }
            const auto end = start + milliseconds(pulse.durationMs + pulse.pauseMs);
            if (mCondition.wait_until(lock, end, [&] { return mGeneration != generation; })) {
                interrupted = true;
                break;
            }
        }
        mPulseUsesAmplitude = false;
        if (interrupted || !callback) continue;

        lock.unlock();
        (void)callback->onComplete();
        lock.lock();
    }
    stop();
}

ndk::ScopedAStatus Vibrator::play(std::vector<Pulse> pulses,
                                  const std::shared_ptr<IVibratorCallback>& callback) {
    if (!mFd.ok()) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    {
        std::lock_guard<std::mutex> lock(mLock);
        mPulses = std::move(pulses);
        mCallback = callback;
        mGeneration++;
    }
    mCondition.notify_all();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getCapabilities(int32_t* _aidl_return) {
    *_aidl_return = mFd.ok() ? IVibrator::CAP_ON_CALLBACK | IVibrator::CAP_PERFORM_CALLBACK |
                                       IVibrator::CAP_AMPLITUDE_CONTROL
                             : 0;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::off() {
    if (!mFd.ok()) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    {
        std::lock_guard<std::mutex> lock(mLock);
        mPulses.clear();
        mCallback = nullptr;
        mPulseUsesAmplitude = false;
        mGeneration++;
        stop();
    }
    mCondition.notify_all();
    return ndk::ScopedAStatus::ok();
}

// At the amplitude set (a strength below 0 says so)
ndk::ScopedAStatus Vibrator::on(int32_t timeoutMs,
                                const std::shared_ptr<IVibratorCallback>& callback) {
    if (timeoutMs <= 0) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    return play({{timeoutMs, -1.0f, 0}}, callback);
}

ndk::ScopedAStatus Vibrator::perform(Effect effect, EffectStrength strength,
                                     const std::shared_ptr<IVibratorCallback>& callback,
                                     int32_t* _aidl_return) {
    const float overdrive = kOverdrive * effectStrength(strength);
    std::vector<Pulse> pulses;

    switch (effect) {
        case Effect::TICK:
            pulses = {{kTickMs, overdrive, 0}};
            break;
        case Effect::CLICK:
            pulses = {{kClickMs, overdrive, 0}};
            break;
        case Effect::HEAVY_CLICK:
            pulses = {{kHeavyClickMs, overdrive, 0}};
            break;
        case Effect::DOUBLE_CLICK:
            pulses = {{kClickMs, overdrive, kDoubleClickPauseMs}, {kClickMs, overdrive, 0}};
            break;
        default:
            return unsupported();
    }

    int32_t durationMs = 0;
    for (const Pulse& pulse : pulses) durationMs += pulse.durationMs + pulse.pauseMs;

    ndk::ScopedAStatus status = play(std::move(pulses), callback);
    if (status.isOk()) *_aidl_return = durationMs;
    return status;
}

ndk::ScopedAStatus Vibrator::getSupportedEffects(std::vector<Effect>* _aidl_return) {
    *_aidl_return = {Effect::TICK, Effect::CLICK, Effect::HEAVY_CLICK, Effect::DOUBLE_CLICK};
    return ndk::ScopedAStatus::ok();
}

// Applies to the vibration playing, if from on(), and to the next ones
ndk::ScopedAStatus Vibrator::setAmplitude(float amplitude) {
    if (amplitude <= 0.0f || amplitude > 1.0f)
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    if (!mFd.ok()) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);

    std::lock_guard<std::mutex> lock(mLock);
    mAmplitude = amplitude;
    if (mPulseUsesAmplitude) {
        const auto remaining = std::chrono::duration_cast<milliseconds>(mPulseEnd -
                                                                        steady_clock::now());
        if (remaining.count() > 0) rumble(static_cast<int32_t>(remaining.count()), amplitude);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::performVendorEffect(const VendorEffect&,
                                                 const std::shared_ptr<IVibratorCallback>&) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::setExternalControl(bool) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getCompositionDelayMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getCompositionSizeMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getSupportedPrimitives(std::vector<CompositePrimitive>*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getPrimitiveDuration(CompositePrimitive, int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::compose(const std::vector<CompositeEffect>&,
                                     const std::shared_ptr<IVibratorCallback>&) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getSupportedAlwaysOnEffects(std::vector<Effect>*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::alwaysOnEnable(int32_t, Effect, EffectStrength) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::alwaysOnDisable(int32_t) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getResonantFrequency(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getQFactor(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getFrequencyResolution(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getFrequencyMinimum(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getBandwidthAmplitudeMap(std::vector<float>*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getPwlePrimitiveDurationMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getPwleCompositionSizeMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getSupportedBraking(std::vector<Braking>*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::composePwle(const std::vector<PrimitivePwle>&,
                                         const std::shared_ptr<IVibratorCallback>&) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getFrequencyToOutputAccelerationMap(
        std::vector<FrequencyAccelerationMapEntry>*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getPwleV2PrimitiveDurationMaxMillis(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getPwleV2PrimitiveDurationMinMillis(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getPwleV2CompositionSizeMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::composePwleV2(const CompositePwleV2&,
                                           const std::shared_ptr<IVibratorCallback>&) {
    return unsupported();
}

}  // namespace aidl::android::hardware::vibrator
