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
 * The tablet's vibrator is a coin motor (an eccentric rotating mass) that
 * PM8150L's LDO7 powers, at 3.3 V as on stock: it is on or off, at one
 * strength. The kernel's regulator-haptic driver turns the regulator on for
 * a rumble effect. Effects are short pulses, long enough for the motor to
 * spin up, and shorter for lighter effects.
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
#include <string>

#include <android-base/logging.h>

namespace aidl::android::hardware::vibrator {

namespace {

using std::chrono::milliseconds;
using std::chrono::steady_clock;

// The shortest the motor is on for: X4's key taps, clicks of 20 to 30 ms,
// were barely felt, as the coin motor takes about that long to spin up
constexpr int32_t kMinPulseMs = 35;

// The effects, at full strength
constexpr int32_t kTickMs = 35;
constexpr int32_t kClickMs = 50;
constexpr int32_t kHeavyClickMs = 70;
constexpr int32_t kDoubleClickPauseMs = 100;

// The motor's only strength: the regulator on
constexpr uint16_t kMagnitude = 0xffff;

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

// The first input device with a rumble effect: regulator-haptic's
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

// An effect's length, for its strength
int32_t effectMs(int32_t ms, EffectStrength strength) {
    switch (strength) {
        case EffectStrength::LIGHT:
            return std::max(ms * 7 / 10, kMinPulseMs);
        case EffectStrength::MEDIUM:
            return std::max(ms * 85 / 100, kMinPulseMs);
        case EffectStrength::STRONG:
        default:
            return ms;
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
bool Vibrator::rumble(int32_t durationMs) {
    ff_effect effect = {};

    effect.type = FF_RUMBLE;
    effect.id = mEffectId;
    effect.u.rumble.strong_magnitude = kMagnitude;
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

            if (pulse.durationMs > 0) rumble(pulse.durationMs);
            const auto end = start + milliseconds(pulse.durationMs + pulse.pauseMs);
            if (mCondition.wait_until(lock, end, [&] { return mGeneration != generation; })) {
                interrupted = true;
                break;
            }
        }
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
    *_aidl_return = mFd.ok() ? IVibrator::CAP_ON_CALLBACK | IVibrator::CAP_PERFORM_CALLBACK : 0;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::off() {
    if (!mFd.ok()) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    {
        std::lock_guard<std::mutex> lock(mLock);
        mPulses.clear();
        mCallback = nullptr;
        mGeneration++;
        stop();
    }
    mCondition.notify_all();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::on(int32_t timeoutMs,
                                const std::shared_ptr<IVibratorCallback>& callback) {
    if (timeoutMs <= 0) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    return play({{std::max(timeoutMs, kMinPulseMs), 0}}, callback);
}

ndk::ScopedAStatus Vibrator::perform(Effect effect, EffectStrength strength,
                                     const std::shared_ptr<IVibratorCallback>& callback,
                                     int32_t* _aidl_return) {
    const int32_t clickMs = effectMs(kClickMs, strength);
    std::vector<Pulse> pulses;

    switch (effect) {
        case Effect::TICK:
            pulses = {{effectMs(kTickMs, strength), 0}};
            break;
        case Effect::CLICK:
            pulses = {{clickMs, 0}};
            break;
        case Effect::HEAVY_CLICK:
            pulses = {{effectMs(kHeavyClickMs, strength), 0}};
            break;
        case Effect::DOUBLE_CLICK:
            pulses = {{clickMs, kDoubleClickPauseMs}, {clickMs, 0}};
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

// The motor has one strength
ndk::ScopedAStatus Vibrator::setAmplitude(float) {
    return unsupported();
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
