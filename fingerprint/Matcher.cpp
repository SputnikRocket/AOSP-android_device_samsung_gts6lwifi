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

#define LOG_TAG "gts6lwifi-fingerprint-matcher"

#include "Matcher.h"

#include <endian.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <span>
#include <string_view>

#include <android-base/logging.h>
#include <hardware/hw_auth_token.h>

using namespace std::chrono_literals;

namespace gts6lwifi {

using dualfp::Answer;
using dualfp::Control;
using dualfp::Dualfp;
using dualfp::Step;

namespace {

// What stock's device tree calls this tablet's sensor, in the size that the
// application takes
constexpr char kModel[10] = "T865";

// As large as stock's library lets the user's secure ID get
constexpr size_t kSecureIdAnswerSize = 0x80000;

// The application may ask for more steps after a capture for this long. Then
// it is told to start over.
constexpr std::chrono::milliseconds kFinishTime = 5s;

// If the application wants to sleep, but not for how long
constexpr uint32_t kDefaultSleepMs = 100;

constexpr uint32_t kProgressDone = 100;

std::string nameOf(const Matcher::User& user) {
    return "User_" + std::to_string(user.id);
}

dualfp::User toAppUser(const Matcher::User& user) {
    return {nameOf(user), user.storage.directory()};
}

// Whether it is as long as it says. A shorter one couldn't be used again.
bool isComplete(std::span<const uint8_t> data) {
    uint32_t size;
    if (data.size() < sizeof(size)) return false;
    memcpy(&size, data.data(), sizeof(size));
    return be32toh(size) + dualfp::kEncryptionOverhead == data.size();
}

std::optional<uint64_t> toNumber(const dualfp::Bytes& bytes) {
    uint64_t number;
    if (bytes.size() != sizeof(number)) return std::nullopt;
    memcpy(&number, bytes.data(), sizeof(number));
    return be64toh(number);
}

Matcher::Image toImage(uint32_t image) {
    if (image & dualfp::kImagePartial) return Matcher::Image::kPartial;
    if (image & dualfp::kImageDirty) return Matcher::Image::kDirty;
    if (image & dualfp::kImageTooSlow) return Matcher::Image::kTooSlow;
    if (image & dualfp::kImageTooFast) return Matcher::Image::kTooFast;
    return Matcher::Image::kInsufficient;
}

std::chrono::milliseconds toTimeout(uint32_t waitMs) {
    return waitMs == dualfp::kWaitForever ? Finger::kForever : std::chrono::milliseconds(waitMs);
}

}  // namespace

template <typename Send, typename OnAnswer>
Matcher::Outcome Matcher::run(Phase phase, Send send, OnAnswer onAnswer) {
    const auto deadline = std::chrono::steady_clock::now() + kFinishTime;
    Step step = Step::kStart;
    while (true) {
        const auto answer = send(step);
        if (answer.result == dualfp::kNoAnswer) return Outcome::kFailed;
        onAnswer(answer);
        if (answer.result == dualfp::kTimeout) return Outcome::kTimedOut;
        if (answer.result != dualfp::kOk || answer.next == Step::kNone) return Outcome::kDone;

        const Outcome outcome = take(answer, phase);
        if (outcome != Outcome::kDone) return outcome;
        if (isFinish(phase) && std::chrono::steady_clock::now() > deadline) {
            return Outcome::kTimedOut;
        }
        // These two go back to it
        const bool repeat = answer.next == Step::kWaitForFinger || answer.next == Step::kContinue;
        step = repeat ? answer.next : Step::kStart;
    }
}

Matcher::Outcome Matcher::take(const Answer& answer, Phase phase) {
    switch (answer.next) {
        case Step::kWaitForFinger:
            return waitForFinger(answer.waitMs, phase);
        case Step::kWaitForLift: {
            useLight();
            const auto timeout = isFinish(phase) ? std::min(toTimeout(answer.waitMs), kFinishTime)
                                                 : toTimeout(answer.waitMs);
            return mParts.finger->waitUntilLifted(timeout) == Finger::Waited::kStopped
                           ? Outcome::kStopped
                           : Outcome::kDone;
        }
        case Step::kCaptureStarts:
            captureStarts();
            return Outcome::kDone;
        case Step::kCaptureDone:
            useLight();
            return Outcome::kDone;
        case Step::kSleep:
            return sleep(answer.waitMs ? answer.waitMs : kDefaultSleepMs);
        case Step::kReset:
            if (!mParts.sensor->reset()) return Outcome::kFailed;
            return sleep(answer.waitMs);
        case Step::kPowerCycle:
        case Step::kPowerCycleAgain: {
            mParts.sensor->powerOff();
            const Outcome outcome = sleep(answer.waitMs);
            if (outcome != Outcome::kDone) return outcome;
            return mParts.sensor->powerOn() ? Outcome::kDone : Outcome::kFailed;
        }
        case Step::kStart:
        case Step::kContinue:
            return Outcome::kDone;
        default:
            LOG(ERROR) << "the application asks for step " << static_cast<uint32_t>(answer.next);
            return Outcome::kFailed;
    }
}

Matcher::Outcome Matcher::waitForFinger(uint32_t waitMs, Phase phase) {
    if (phase == Phase::kPrepare) {
        LOG(ERROR) << "the application wants a finger to prepare";
        return Outcome::kFailed;
    }
    // It isn't going to be used
    if (phase == Phase::kLastFinish) return Outcome::kTimedOut;

    // Android may wait for a finger for as long as the screen is on
    const bool powerOff = phase == Phase::kIdentify;
    if (powerOff) mParts.sensor->powerOff();
    const Finger::Waited waited = mParts.finger->waitUntilLit(toTimeout(waitMs));
    if (waited == Finger::Waited::kStopped) return Outcome::kStopped;
    if (powerOff && !mParts.sensor->powerOn()) return Outcome::kFailed;
    if (waited == Finger::Waited::kDone) {
        mParts.light->turnOn();
        // It may be gone already, and nobody else would turn the light off
        if (!mParts.finger->isLit()) mParts.light->turnOff();
    }
    return Outcome::kDone;
}

Matcher::Outcome Matcher::sleep(uint32_t waitMs) {
    if (waitMs == 0) return Outcome::kDone;
    return mParts.finger->sleep(std::chrono::milliseconds(waitMs)) == Finger::Waited::kStopped
                   ? Outcome::kStopped
                   : Outcome::kDone;
}

void Matcher::captureStarts() {
    const uint8_t lit = mParts.finger->isLit();
    mParts.app->control(Control::kFingerIsLit, "", {&lit, 1});
    if (const auto temperature = mParts.batteryTemperature()) {
        mParts.app->control(Control::kBatteryTemperature, "",
                            {reinterpret_cast<const uint8_t*>(&*temperature),
                             sizeof(*temperature)});
    }
}

void Matcher::useLight() {
    mParts.finger->lightIsUsed();
    mParts.light->turnOff();
}

Matcher::Outcome Matcher::finish(Phase phase, Answer (Dualfp::*send)(), uint32_t cancel) {
    uint32_t result = dualfp::kOk;
    const Outcome outcome = run(
            phase, [&](Step) { return (mParts.app.get()->*send)(); },
            [&](const Answer& answer) { result = answer.result; });
    if (outcome == Outcome::kTimedOut) {
        // The finger stays. The next touch is a new start.
        mParts.app->cancel(cancel);
        return Outcome::kDone;
    }
    if (outcome == Outcome::kDone && result != dualfp::kOk) {
        LOG(ERROR) << "finishing failed: " << result;
        return Outcome::kFailed;
    }
    return outcome;
}

Matcher::Outcome Matcher::end(Outcome outcome, uint32_t cancel) {
    useLight();
    mParts.finger->forget();
    if (outcome != Outcome::kDone) mParts.app->cancel(cancel);
    mParts.sensor->powerOff();
    if (!mParts.app->isOpen()) mPrepared = false;
    return outcome;
}

bool Matcher::calibrate() {
    // The factory's is only for the first time, or if the saved one is lost
    std::vector<Bytes> calibrations;
    for (const std::string& path : {mParts.calibration.saved, mParts.calibration.factory}) {
        if (auto calibration = readFile(path)) calibrations.push_back(std::move(*calibration));
    }
    calibrations.emplace_back();

    for (const Bytes& calibration : calibrations) {
        dualfp::Prepared prepared;
        const Step start = calibration.empty() ? Step::kStartWithoutCalibration : Step::kStart;
        const Outcome outcome = run(
                Phase::kPrepare,
                [&](Step step) {
                    return mParts.app->prepare(step == Step::kStart ? start : step, calibration);
                },
                [&](const dualfp::Prepared& answer) { prepared = answer; });
        if (outcome != Outcome::kDone) return false;
        if (prepared.result == dualfp::kBadCalibration) continue;
        if (prepared.result != dualfp::kOk) {
            LOG(ERROR) << "the application can't use the sensor: " << prepared.result;
            return false;
        }
        if (isComplete(prepared.calibration) && prepared.calibration != calibration) {
            replaceFile(mParts.calibration.saved, prepared.calibration);
        }
        return true;
    }
    LOG(ERROR) << "the application accepts no calibration";
    return false;
}

bool Matcher::prepare() {
    if (mPrepared && mParts.app->isOpen()) return true;
    mPrepared = false;
    if (!mParts.app->open()) {
        LOG(ERROR) << "the application isn't loaded";
        return false;
    }
    if (!mParts.sensor->powerOn()) return false;

    const bool calibrated = calibrate();
    if (calibrated) {
        mParts.app->control(Control::kModel, "",
                            {reinterpret_cast<const uint8_t*>(kModel), sizeof(kModel)});
        // Stock's library has nothing to load here either
        mParts.app->control(Control::kLoadBackground, "", {});
    }
    mParts.sensor->powerOff();
    mPrepared = calibrated && mParts.app->isOpen();
    return mPrepared;
}

bool Matcher::restoreTokenKey() {
    if (!mTokenKey.empty() &&
        mParts.app->control(Control::kRestoreTokenKey, "", mTokenKey) == dualfp::kOk) {
        return true;
    }
    const std::optional<Bytes> key = mParts.fetchTokenKey();
    if (!key) return false;
    const uint32_t result = mParts.app->setTokenKey(*key, &mTokenKey);
    if (result != dualfp::kOk) LOG(ERROR) << "the token key wasn't accepted: " << result;
    return result == dualfp::kOk;
}

std::optional<uint64_t> Matcher::beginEnroll() {
    if (!prepare()) return std::nullopt;
    Bytes challenge(sizeof(uint64_t));
    const uint32_t result = mParts.app->control(Control::kBeginEnroll, "", {}, &challenge);
    if (result != dualfp::kOk) LOG(ERROR) << "there is no challenge: " << result;
    return result == dualfp::kOk ? toNumber(challenge) : std::nullopt;
}

void Matcher::endEnroll() {
    if (prepare()) mParts.app->control(Control::kEndEnroll, "", {});
}

bool Matcher::storeFinger(const User& user, uint32_t finger, const Bytes& fingerTemplate) {
    // The secure ID first: it is what a new finger changes
    Bytes secureId(kSecureIdAnswerSize);
    if (mParts.app->control(Control::kMakeSecureId, nameOf(user), {}, &secureId) != dualfp::kOk ||
        secureId.empty() || secureId.size() > dualfp::kMaxSecureId) {
        LOG(ERROR) << "the application made no secure ID";
        return false;
    }
    return user.storage.storeSecureId(secureId) &&
           user.storage.storeTemplate(finger, fingerTemplate);
}

Matcher::Outcome Matcher::enroll(const User& user, const Bytes& token,
                                 const EnrollEvents& events) {
    const std::optional<uint32_t> finger = user.storage.freeFinger();
    if (!finger) return Outcome::kNoSpace;
    if (!prepare() || !restoreTokenKey()) return Outcome::kFailed;

    Bytes noSecureId;
    if (const uint32_t result = mParts.app->checkToken(token, &noSecureId);
        result != dualfp::kOk) {
        LOG(ERROR) << "the token isn't valid: " << result;
        return Outcome::kRefused;
    }
    if (!mParts.sensor->powerOn()) return Outcome::kFailed;

    const dualfp::User appUser = toAppUser(user);
    uint32_t progress = 0;
    while (progress < kProgressDone) {
        Answer started;
        Outcome outcome = run(
                Phase::kEnroll,
                [&](Step step) { return mParts.app->startEnroll(step, appUser, *finger); },
                [&](const Answer& answer) { started = answer; });
        if (outcome == Outcome::kDone && started.result != dualfp::kOk) outcome = Outcome::kFailed;
        if (outcome != Outcome::kDone) return end(outcome, dualfp::kCancelEnroll);

        dualfp::EnrollCapture capture;
        outcome = run(
                Phase::kEnroll, [&](Step) { return mParts.app->captureEnroll(); },
                [&](dualfp::EnrollCapture answer) { capture = std::move(answer); });
        const bool usable = capture.result == dualfp::kOk;
        if (outcome == Outcome::kDone && !usable && capture.result != dualfp::kBadImage &&
            capture.result != dualfp::kNotEnrolled) {
            LOG(ERROR) << "enrolling failed: " << capture.result;
            outcome = Outcome::kFailed;
        }
        if (outcome != Outcome::kDone) return end(outcome, dualfp::kCancelEnroll);
        useLight();

        progress = std::min(capture.progress, kProgressDone);
        events.onImage(usable ? Image::kGood : toImage(capture.image));
        const bool done = usable && progress == kProgressDone;
        if (done && (!isComplete(capture.fingerTemplate) ||
                     !storeFinger(user, *finger, capture.fingerTemplate))) {
            return end(Outcome::kFailed, dualfp::kCancelEnroll);
        }
        if (!done) progress = std::min(progress, kProgressDone - 1);
        // Android doesn't tell of the finger any more
        if (done) mParts.finger->forget();
        if (usable) events.onProgress(*finger, kProgressDone - progress);

        outcome = finish(done ? Phase::kLastFinish : Phase::kFinish, &Dualfp::finishEnroll,
                         dualfp::kCancelEnroll);
        if (outcome != Outcome::kDone && !done) return end(outcome, dualfp::kCancelEnroll);
    }
    return end(Outcome::kDone, dualfp::kCancelEnroll);
}

Matcher::Outcome Matcher::startIdentify(const User& user, uint64_t challenge) {
    const Bytes templates = user.storage.templates();
    const Bytes secureId = user.storage.secureId();
    if (templates.empty() || secureId.empty() ||
        templates.size() > dualfp::kMaxTemplatePieces * dualfp::kTemplatePiece) {
        LOG(ERROR) << "the user has no fingers that can be used";
        return Outcome::kRefused;
    }
    hw_auth_token_t token = {};
    token.challenge = challenge;
    token.authenticator_type = htobe32(HW_AUTH_FINGERPRINT);
    static_assert(sizeof(token) == dualfp::kTokenSize);
    const dualfp::Identity identity = {secureId,
                                       {reinterpret_cast<const uint8_t*>(&token), sizeof(token)}};

    // A piece that isn't full tells the application that it was the last
    const dualfp::User appUser = toAppUser(user);
    const uint32_t last = static_cast<uint32_t>(std::min(
            templates.size() / dualfp::kTemplatePiece, dualfp::kMaxTemplatePieces - 1));
    const auto piece = [&](uint32_t i) {
        const auto rest = std::span(templates).subspan(i * dualfp::kTemplatePiece);
        return rest.first(std::min(rest.size(), dualfp::kTemplatePiece));
    };
    Answer started;
    const Outcome outcome = run(
            Phase::kIdentify,
            [&](Step) {
                for (uint32_t i = 0; i < last; i++) {
                    const Answer answer =
                            mParts.app->startIdentify(appUser, i, piece(i), identity);
                    if (answer.result != dualfp::kOk) return answer;
                }
                return mParts.app->startIdentify(appUser, last, piece(last), identity);
            },
            [&](const Answer& answer) { started = answer; });
    if (outcome == Outcome::kDone && started.result != dualfp::kOk) {
        LOG(ERROR) << "identifying failed to start: " << started.result;
        return Outcome::kFailed;
    }
    return outcome;
}

Matcher::Outcome Matcher::identify(const User& user, uint64_t challenge,
                                   const IdentifyEvents& events) {
    if (!prepare() || !restoreTokenKey() || !mParts.sensor->powerOn()) return Outcome::kFailed;

    bool goOn = true;
    while (goOn) {
        Outcome outcome = startIdentify(user, challenge);
        if (outcome != Outcome::kDone) return end(outcome, dualfp::kCancelIdentify);

        // The match comes with one of the answers, not always with the last
        uint32_t result = dualfp::kOk;
        uint32_t image = 0;
        uint32_t finger = 0;
        Bytes changedTemplate;
        bool liftedTooSoon = false;
        outcome = run(
                Phase::kIdentify, [&](Step) { return mParts.app->captureIdentify(); },
                [&](dualfp::IdentifyCapture capture) {
                    result = capture.result;
                    image = capture.image;
                    if (capture.next == Step::kCaptureStarts) events.onStart();
                    if (capture.next == Step::kCaptureDone) {
                        liftedTooSoon = !mParts.finger->isLit();
                    }
                    if (!capture.fingerTemplate.empty()) {
                        changedTemplate = std::move(capture.fingerTemplate);
                    }
                    if (finger == 0 && capture.finger != 0 && !capture.token.empty()) {
                        finger = capture.finger;
                        useLight();
                        // Android has what it wanted, and won't tell of the
                        // finger any more
                        mParts.finger->forget();
                        events.onMatch(finger, capture.token);
                    }
                });
        if (finger != 0) {
            if (isComplete(changedTemplate)) user.storage.storeTemplate(finger, changedTemplate);
            goOn = false;
            if (outcome != Outcome::kDone) {
                end(outcome, dualfp::kCancelIdentify);
                return Outcome::kDone;
            }
        } else if (outcome != Outcome::kDone) {
            return end(outcome, dualfp::kCancelIdentify);
        } else if (result == dualfp::kBadImage) {
            useLight();
            events.onImage(liftedTooSoon ? Image::kLiftedTooSoon : toImage(image));
        } else if (result == dualfp::kOk || result == dualfp::kNoMatch) {
            useLight();
            goOn = events.onMismatch();
        } else {
            LOG(ERROR) << "identifying failed: " << result;
            return end(Outcome::kFailed, dualfp::kCancelIdentify);
        }

        outcome = finish(goOn ? Phase::kFinish : Phase::kLastFinish, &Dualfp::finishIdentify,
                         dualfp::kCancelIdentify);
        if (outcome != Outcome::kDone && goOn) return end(outcome, dualfp::kCancelIdentify);
    }
    return end(Outcome::kDone, dualfp::kCancelIdentify);
}

Matcher::Outcome Matcher::checkToken(const User& user, const Bytes& token) {
    if (!prepare() || !restoreTokenKey()) return Outcome::kFailed;
    // What it makes of the secure ID isn't kept: the user is the same one
    Bytes secureId = user.storage.secureId();
    const uint32_t result = mParts.app->checkToken(token, &secureId);
    if (result == dualfp::kNoAnswer) return Outcome::kFailed;
    if (result != dualfp::kOk) LOG(ERROR) << "the token isn't valid: " << result;
    return result == dualfp::kOk ? Outcome::kDone : Outcome::kRefused;
}

std::optional<uint64_t> Matcher::authenticatorId(const User& user) {
    if (user.storage.fingers().empty()) return 0;
    if (!prepare()) return std::nullopt;
    Bytes id(sizeof(uint64_t));
    const uint32_t result = mParts.app->control(Control::kGetAuthenticatorId, nameOf(user),
                                                user.storage.secureId(), &id);
    if (result != dualfp::kOk) LOG(ERROR) << "there is no authenticator ID: " << result;
    return result == dualfp::kOk ? toNumber(id) : std::nullopt;
}

}  // namespace gts6lwifi
