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
 *
 * Samsung's vibrator HAL plays AOSP's effects as far shorter pulses: a
 * click, a tick and a heavy click are the motor on for 7 ms, and a double
 * click 10 ms, a 70 ms pause and 15 ms. Played on this tablet, none of them
 * is felt, nor are 30 ms; 60 ms are. One UI's own feedback goes through
 * Samsung's extensions to the HAL, not through these effects.
 *
 * Amplitude is played as length, for short vibrations: the motor stops once
 * it has run as long as the asked amplitudes, over the time, add up to
 * (but runs for the shortest felt pulse at least). SystemUI's volume steps,
 * for one, are 60 ms of 4 to 20 % amplitude: at full strength throughout
 * they are too strong. Longer vibrations, such as ringtones and
 * alarms, keep their length, and their rhythm.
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
#include <utility>

#include <android-base/logging.h>

namespace aidl::android::hardware::vibrator {

namespace {

using std::chrono::milliseconds;
using std::chrono::steady_clock;

// The shortest the motor is on for: clicks of 20 to 30 ms are barely felt,
// as the coin motor takes about that long to spin up
constexpr int32_t kMinPulseMs = 35;

// The effects, at full strength. Clicks of 42 ms (medium strength) are
// still a little weak, and a tick of 35 ms at medium strength isn't felt
// at all
constexpr int32_t kTickMs = 55;
constexpr int32_t kClickMs = 60;
constexpr int32_t kHeavyClickMs = 80;
constexpr int32_t kDoubleClickPauseMs = 100;

// The longest vibration whose amplitude is played as length
constexpr int32_t kScaledMaxMs = 150;

// The longest effect the kernel takes a length for
constexpr int32_t kMaxEffectMs = 0xffff;

// The motor's only strength: the regulator on
constexpr uint16_t kMagnitude = 0xffff;

bool hasRumble(int fd) {
    unsigned long
            ffBits[(FF_MAX + 1 + 8 * sizeof(unsigned long) - 1) / (8 * sizeof(unsigned long))] = {};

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

// An effect's length, at a strength in percent
int32_t effectMs(int32_t ms, int32_t percent) {
    return std::max(ms * percent / 100, kMinPulseMs);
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

// Starts a rumble, replacing the one playing; with mLock held. The kernel
// stops it at its end, unless it is longer than an effect can be.
bool Vibrator::rumble(int32_t durationMs) {
    ff_effect effect = {};

    effect.type = FF_RUMBLE;
    effect.id = mEffectId;
    effect.u.rumble.strong_magnitude = kMagnitude;
    effect.replay.length = durationMs > kMaxEffectMs
                                   ? 0  // until stopped
                                   : static_cast<uint16_t>(std::max(durationMs, 1));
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

// Plays a pulse of on(), for at most durationMs, as long as its amplitudes
// add up to, and the pause after it; false if interrupted. With mLock held.
bool Vibrator::playScaled(std::unique_lock<std::mutex>& lock, uint64_t generation,
                          const Pulse& pulse) {
    using fms = std::chrono::duration<float, std::milli>;

    const auto start = steady_clock::now();
    const auto end = start + milliseconds(pulse.durationMs);
    auto last = start;
    float amplitude = mAmplitude;
    float playedMs = 0;  // at full strength, as asked so far

    rumble(pulse.durationMs);
    while (true) {
        const auto now = steady_clock::now();

        playedMs += amplitude * fms(now - last).count();
        last = now;
        amplitude = mAmplitude;

        const float remainingMs = std::max(fms(end - now).count(), 0.0f);
        const float lengthMs =
                std::max(playedMs + amplitude * remainingMs, static_cast<float>(kMinPulseMs));
        const auto stopAt = std::min(
                start + std::chrono::duration_cast<steady_clock::duration>(fms(lengthMs)), end);
        if (now >= stopAt) break;

        const uint64_t amplitudes = mAmplitudes;
        if (mCondition.wait_until(lock, stopAt, [&] {
                return mGeneration != generation || mAmplitudes != amplitudes;
            })) {
            if (mGeneration != generation) return false;
        }
    }
    stop();

    return !mCondition.wait_until(lock, end + milliseconds(pulse.pauseMs),
                                  [&] { return mGeneration != generation; });
}

// Plays each vibration's pulses; a new one, or off(), interrupts it
void Vibrator::worker() {
    std::unique_lock<std::mutex> lock(mLock);
    // The generation before the first vibration, which may come before this
    // thread runs
    uint64_t played = 0;

    while (!mQuit) {
        mCondition.wait(lock, [&] { return mQuit || mGeneration != played; });
        if (mQuit) break;

        const uint64_t generation = played = mGeneration;
        const std::vector<Pulse> pulses = mPulses;
        const bool scaled = mScaled;
        const std::shared_ptr<IVibratorCallback> callback = mCallback;
        bool interrupted = false;

        for (const Pulse& pulse : pulses) {
            if (scaled && pulse.durationMs <= kScaledMaxMs) {
                if (!playScaled(lock, generation, pulse)) {
                    interrupted = true;
                    break;
                }
                continue;
            }

            const auto start = steady_clock::now();

            if (pulse.durationMs > 0) rumble(pulse.durationMs);
            const auto end = start + milliseconds(int64_t{pulse.durationMs} + pulse.pauseMs);
            if (mCondition.wait_until(lock, end, [&] { return mGeneration != generation; })) {
                interrupted = true;
                break;
            }
            if (pulse.durationMs > kMaxEffectMs) stop();
        }
        if (interrupted || !callback) continue;

        lock.unlock();
        (void)callback->onComplete();
        lock.lock();
    }
    stop();
}

ndk::ScopedAStatus Vibrator::play(std::vector<Pulse> pulses, bool scaled,
                                  const std::shared_ptr<IVibratorCallback>& callback) {
    if (!mFd.ok()) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    {
        std::lock_guard<std::mutex> lock(mLock);
        mPulses = std::move(pulses);
        mScaled = scaled;
        // Until Android sets the vibration's amplitude, right after
        mAmplitude = 1.0f;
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
        mGeneration++;
        stop();
    }
    mCondition.notify_all();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::on(int32_t timeoutMs,
                                const std::shared_ptr<IVibratorCallback>& callback) {
    if (timeoutMs <= 0) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    return play({{std::max(timeoutMs, kMinPulseMs), 0}}, true, callback);
}

ndk::ScopedAStatus Vibrator::perform(Effect effect, EffectStrength strength,
                                     const std::shared_ptr<IVibratorCallback>& callback,
                                     int32_t* _aidl_return) {
    int32_t percent;

    switch (strength) {
        case EffectStrength::LIGHT:
            percent = 70;
            break;
        case EffectStrength::MEDIUM:
            percent = 85;
            break;
        case EffectStrength::STRONG:
            percent = 100;
            break;
        default:
            return unsupported();
    }

    const int32_t clickMs = effectMs(kClickMs, percent);
    std::vector<Pulse> pulses;

    switch (effect) {
        case Effect::TICK:
            pulses = {{effectMs(kTickMs, percent), 0}};
            break;
        case Effect::CLICK:
            pulses = {{clickMs, 0}};
            break;
        case Effect::HEAVY_CLICK:
            pulses = {{effectMs(kHeavyClickMs, percent), 0}};
            break;
        case Effect::DOUBLE_CLICK:
            pulses = {{clickMs, kDoubleClickPauseMs}, {clickMs, 0}};
            break;
        default:
            return unsupported();
    }

    int32_t durationMs = 0;
    for (const Pulse& pulse : pulses) durationMs += pulse.durationMs + pulse.pauseMs;

    ndk::ScopedAStatus status = play(std::move(pulses), false, callback);
    if (status.isOk()) *_aidl_return = durationMs;
    return status;
}

ndk::ScopedAStatus Vibrator::getSupportedEffects(std::vector<Effect>* _aidl_return) {
    *_aidl_return = {Effect::TICK, Effect::CLICK, Effect::HEAVY_CLICK, Effect::DOUBLE_CLICK};
    return ndk::ScopedAStatus::ok();
}

// Played as length, for short vibrations of on()
ndk::ScopedAStatus Vibrator::setAmplitude(float amplitude) {
    if (!(amplitude > 0.0f && amplitude <= 1.0f))
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    if (!mFd.ok()) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    {
        std::lock_guard<std::mutex> lock(mLock);
        mAmplitude = amplitude;
        mAmplitudes++;
    }
    mCondition.notify_all();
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
