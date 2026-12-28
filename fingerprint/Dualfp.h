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
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Messages.h"
#include "TrustedApp.h"

namespace gts6lwifi::dualfp {

using Bytes = std::vector<uint8_t>;

// Instead of a result, when the application couldn't be reached
constexpr uint32_t kNoAnswer = 0xffffffff;

// What every command is answered with
struct Answer {
    uint32_t result = kNoAnswer;
    Step next = Step::kNone;
    uint32_t waitMs = 0;
};

struct Prepared : Answer {
    Bytes calibration;  // to be given back the next time
};

struct EnrollCapture : Answer {
    uint32_t image = 0;     // kImage*
    uint32_t progress = 0;  // in percent
    Bytes fingerTemplate;   // once that is 100
};

struct IdentifyCapture : Answer {
    uint32_t image = 0;
    uint32_t finger = 0;   // that matches, or 0
    Bytes fingerTemplate;  // of that finger, if the application changed it
    Bytes token;           // if there is a match: an hw_auth_token_t
};

// The user as the application knows them, for enrolling and identifying
struct User {
    std::string name;
    std::string path;  // of the user's directory
};

// What comes with the templates when identifying
struct Identity {
    std::span<const uint8_t> secureId;
    std::span<const uint8_t> token;  // an unsigned one, with the challenge
};

// Samsung's trusted application for the fingerprint sensor. It has the sensor,
// the matching and the templates' keys, and drives the sequence: each answer
// says what to do next. For one thread.
class Dualfp {
  public:
    using Opener = std::function<std::unique_ptr<TrustedApp>()>;

    explicit Dualfp(Opener opener) : mOpener(std::move(opener)) {}
    static std::unique_ptr<Dualfp> create();

    // After it was lost, too. It has to be prepared again then.
    bool open();
    bool isOpen() const { return mApp != nullptr; }
    void close() { mApp.reset(); }

    Prepared prepare(Step step, std::span<const uint8_t> calibration);

    Answer startEnroll(Step step, const User& user, uint32_t finger);
    EnrollCapture captureEnroll();
    Answer finishEnroll();

    // templates: one piece of them, of up to kTemplatePiece
    Answer startIdentify(const User& user, uint32_t piece,
                         std::span<const uint8_t> templates, const Identity& identity);
    IdentifyCapture captureIdentify();
    Answer finishIdentify();

    void cancel(uint32_t what);

    // The answer's data replaces *answer, and is at most as long as that was
    uint32_t control(Control control, std::string_view user, std::span<const uint8_t> data,
                     Bytes* answer = nullptr);

    // Checks a token's signature, and its challenge if it is to enroll.
    // *secureId is the user's, or empty, and is replaced by one for the token.
    uint32_t checkToken(std::span<const uint8_t> token, Bytes* secureId);

    // The key that signs tokens, encrypted for this application. *restorable
    // is what Control::kRestoreTokenKey takes.
    uint32_t setTokenKey(std::span<const uint8_t> key, Bytes* restorable);

  private:
    template <typename Message>
    Message* command(Command command);
    template <typename Response>
    const Response* send();
    template <typename Response>
    Answer sendStep();

    const Opener mOpener;
    std::unique_ptr<TrustedApp> mApp;
};

}  // namespace gts6lwifi::dualfp
