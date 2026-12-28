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

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Dualfp.h"
#include "Finger.h"
#include "Light.h"
#include "Sensor.h"
#include "Storage.h"

namespace gts6lwifi {

// Enrolls and identifies fingers: takes the application through its sequence,
// and does what it asks for in between. For one thread.
class Matcher {
  public:
    using Bytes = dualfp::Bytes;

    enum class Outcome {
        kDone,
        kStopped,   // by Finger::stop()
        kTimedOut,  // the application waited too long
        kRefused,   // it doesn't accept the token, or there are no fingers
        kNoSpace,   // there are kMaxFingers already
        kFailed,
    };

    enum class Image { kGood, kPartial, kInsufficient, kDirty, kTooSlow, kTooFast, kLiftedTooSoon };

    // Where the calibration of this sensor is
    struct Calibration {
        std::string saved;    // as the application last returned it
        std::string factory;  // on stock's partition, never written
    };

    struct Parts {
        std::unique_ptr<dualfp::Dualfp> app;
        std::function<std::optional<Bytes>()> fetchTokenKey;
        std::unique_ptr<Sensor> sensor;
        std::shared_ptr<Light> light;
        std::shared_ptr<Finger> finger;
        // In tenths of a degree
        std::function<std::optional<int32_t>()> batteryTemperature;
        Calibration calibration;
    };

    struct User {
        int32_t id;
        UserStorage storage;
    };

    // What happens on the way. onMismatch says whether to go on.
    struct EnrollEvents {
        std::function<void(Image)> onImage;
        std::function<void(uint32_t finger, uint32_t remaining)> onProgress;
    };
    struct IdentifyEvents {
        std::function<void()> onStart;
        std::function<void(Image)> onImage;
        std::function<void(uint32_t finger, const Bytes& token)> onMatch;
        std::function<bool()> onMismatch;
    };

    explicit Matcher(Parts parts) : mParts(std::move(parts)) {}
    ~Matcher() { mParts.sensor->powerOff(); }

    // Starts the application if it isn't. Every function below does, too.
    bool prepare();

    std::optional<uint64_t> beginEnroll();
    void endEnroll();
    Outcome enroll(const User& user, const Bytes& token, const EnrollEvents& events);

    // Until a finger matches, or onMismatch returns false: both are kDone
    Outcome identify(const User& user, uint64_t challenge, const IdentifyEvents& events);

    // That it is signed, and for this user
    Outcome checkToken(const User& user, const Bytes& token);

    // Of the user's fingers, or 0 without any
    std::optional<uint64_t> authenticatorId(const User& user);

  private:
    // kLastFinish: there won't be another finger
    enum class Phase { kPrepare, kEnroll, kIdentify, kFinish, kLastFinish };
    static bool isFinish(Phase phase) {
        return phase == Phase::kFinish || phase == Phase::kLastFinish;
    }

    // Sends a command until the application is done with it. onAnswer gets each
    // answer. Returns kDone, whatever the result, if there is one.
    template <typename Send, typename OnAnswer>
    Outcome run(Phase phase, Send send, OnAnswer onAnswer);
    // Returns kDone to go on
    Outcome take(const dualfp::Answer& answer, Phase phase);
    Outcome waitForFinger(uint32_t waitMs, Phase phase);
    Outcome sleep(uint32_t waitMs);
    Outcome finish(Phase phase, dualfp::Answer (dualfp::Dualfp::*send)(), uint32_t cancel);
    void captureStarts();
    void useLight();
    // Sensor off, light off
    Outcome end(Outcome outcome, uint32_t cancel);

    bool calibrate();
    bool restoreTokenKey();
    bool storeFinger(const User& user, uint32_t finger, const Bytes& fingerTemplate);
    Outcome startIdentify(const User& user, uint64_t challenge);

    const Parts mParts;
    bool mPrepared = false;
    Bytes mTokenKey;  // for Control::kRestoreTokenKey
};

}  // namespace gts6lwifi
