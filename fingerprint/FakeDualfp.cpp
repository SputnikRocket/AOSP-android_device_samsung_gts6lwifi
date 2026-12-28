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

#include "FakeDualfp.h"

#include <endian.h>

#include <algorithm>
#include <cstring>

#include <gtest/gtest.h>
#include <hardware/hw_auth_token.h>

namespace gts6lwifi::dualfp {

// Memory like the kernel driver's, with the response behind the command
class FakeDualfp::App : public TrustedApp {
  public:
    explicit App(FakeDualfp* fake) : mFake(fake), mMemory(kBufferSize / sizeof(Line)) {}

    std::span<uint8_t> command(size_t size) override {
        clear();
        mCommandSize = size;
        return {data(), size};
    }
    std::span<uint8_t> response(size_t size) override { return {data() + mCommandSize, size}; }
    std::span<const uint8_t> send(size_t responseSize) override {
        if (!mFake->isLoaded) return {};
        EXPECT_LE(mCommandSize + responseSize, kBufferSize);
        mFake->answer(data(), data() + mCommandSize);
        return {data() + mCommandSize, responseSize};
    }
    std::span<const uint8_t> sendForAnswerOverCommand(size_t) override {
        ADD_FAILURE() << "not this application";
        return {};
    }
    void clear() override { std::ranges::fill(mMemory, Line{}); }

  private:
    struct alignas(64) Line {
        uint8_t bytes[64];
    };

    uint8_t* data() { return mMemory[0].bytes; }

    FakeDualfp* const mFake;
    std::vector<Line> mMemory;
    size_t mCommandSize = 0;
};

std::unique_ptr<TrustedApp> FakeDualfp::open() {
    return isLoaded ? std::make_unique<App>(this) : nullptr;
}

std::vector<uint8_t> FakeDualfp::sized(size_t size, uint8_t fill) {
    std::vector<uint8_t> data(size, fill);
    const uint32_t length = htobe32(static_cast<uint32_t>(size - kEncryptionOverhead));
    memcpy(data.data(), &length, sizeof(length));
    return data;
}

void FakeDualfp::prepare(const PrepareCommand& command, PrepareResponse* response) {
    const std::vector<uint8_t> calibration(command.calibration,
                                           command.calibration + command.calibrationSize);
    EXPECT_EQ(calibration.empty(), command.step == Step::kStartWithoutCalibration);
    if (!calibration.empty() && !acceptedCalibration.empty() &&
        calibration != acceptedCalibration) {
        response->result = kBadCalibration;
        return;
    }
    preparedTimes++;
    const std::vector<uint8_t> updated = sized(300, 0xca);
    memcpy(response->calibration, updated.data(), updated.size());
    response->calibrationSize = static_cast<uint32_t>(updated.size());
}

// The steps of a capture, until it has the image
void FakeDualfp::capture(uint32_t* next, uint32_t* waitMs) {
    static constexpr Step kSteps[] = {Step::kWaitForFinger, Step::kCaptureStarts,
                                      Step::kCaptureDone, Step::kNone};
    *next = static_cast<uint32_t>(kSteps[mStep]);
    *waitMs = kSteps[mStep] == Step::kWaitForFinger ? kWaitForever : 0;
    mStep = (mStep + 1) % std::size(kSteps);
}

void FakeDualfp::control(const ControlCommand& command, ControlResponse* response) {
    controls.push_back(command.control);
    const auto answerNumber = [&](uint64_t number) {
        EXPECT_EQ(response->dataSize, sizeof(number));
        number = htobe64(number);
        memcpy(response->data, &number, sizeof(number));
    };
    switch (command.control) {
        case Control::kBeginEnroll:
            answerNumber(++mChallenge);
            break;
        case Control::kMakeSecureId: {
            EXPECT_GE(response->dataSize, kMaxSecureId);
            mAuthenticatorId++;
            memset(response->data, 0, 200);
            response->data[0] = static_cast<uint8_t>(mAuthenticatorId);
            response->dataSize = 200;
            break;
        }
        case Control::kGetAuthenticatorId:
            EXPECT_EQ(command.dataSize, 200u);
            answerNumber(0xa000 + command.data[0]);
            break;
        case Control::kRestoreTokenKey:
            if (!restoresTokenKey) response->result = 1;
            break;
        case Control::kFingerIsLit:
            wasLit = command.data[0] == 1;
            break;
        default:
            break;
    }
}

void FakeDualfp::answer(const uint8_t* commandMemory, uint8_t* responseMemory) {
    uint32_t next = 0;
    uint32_t waitMs = 0;
    Command id;
    memcpy(&id, commandMemory, sizeof(id));
    switch (id) {
        case Command::kPrepare:
            prepare(*reinterpret_cast<const PrepareCommand*>(commandMemory),
                    reinterpret_cast<PrepareResponse*>(responseMemory));
            break;
        case Command::kEnrollStart:
            enrolledFinger =
                    reinterpret_cast<const EnrollStartCommand*>(commandMemory)->finger;
            mStep = 0;
            break;
        case Command::kIdentifyStart: {
            const auto* command = reinterpret_cast<const IdentifyStartCommand*>(commandMemory);
            if (command->piece == 0) templatesReceived = 0;
            EXPECT_EQ(templatesReceived, command->piece * kTemplatePiece);
            templatesReceived += command->templatesSize;
            EXPECT_EQ(command->secureIdSize, 200u);
            hw_auth_token_t token;
            memcpy(&token, command->token, sizeof(token));
            EXPECT_EQ(be32toh(token.authenticator_type), HW_AUTH_FINGERPRINT);
            mChallenge = token.challenge;
            mStep = 0;
            break;
        }
        case Command::kEnrollCapture: {
            auto* response = reinterpret_cast<EnrollCaptureResponse*>(responseMemory);
            capture(&next, &waitMs);
            if (next == 0) {
                const Touch touch = touches.front();
                touches.pop_front();
                response->result = touch.badImage ? kBadImage : kOk;
                response->image = touch.badImage;
                if (!touch.badImage) mProgress += progressPerTouch;
                response->progress = mProgress;
                if (mProgress >= 100) {
                    const auto data = sized(templateSize, static_cast<uint8_t>(enrolledFinger));
                    memcpy(response->fingerTemplate, data.data(), data.size());
                    response->templateSize = static_cast<uint32_t>(data.size());
                    mProgress = 0;
                }
            }
            break;
        }
        case Command::kIdentifyCapture: {
            auto* response = reinterpret_cast<IdentifyCaptureResponse*>(responseMemory);
            capture(&next, &waitMs);
            if (next == 0) {
                const Touch touch = touches.front();
                touches.pop_front();
                response->image = touch.badImage;
                response->finger = touch.finger;
                if (touch.badImage) {
                    response->result = kBadImage;
                } else if (!touch.finger) {
                    response->result = kNoMatch;
                } else {
                    hw_auth_token_t token = {};
                    token.challenge = mChallenge;
                    token.user_id = 0x1234;
                    token.authenticator_type = htobe32(HW_AUTH_FINGERPRINT);
                    token.timestamp = htobe64(5000);
                    memcpy(response->token, &token, sizeof(token));
                    response->tokenIsSigned = 1;
                }
                if (touch.updatesTemplate) {
                    const auto data = sized(700, 0xee);
                    memcpy(response->fingerTemplate, data.data(), data.size());
                    response->templateSize = static_cast<uint32_t>(data.size());
                }
            }
            break;
        }
        case Command::kEnrollFinish:
        case Command::kIdentifyFinish: {
            next = static_cast<uint32_t>(mStep == 0 ? Step::kWaitForLift : Step::kNone);
            mStep = mStep == 0 ? 1 : 0;
            auto* response = reinterpret_cast<FinishResponse*>(responseMemory);
            response->next = static_cast<Step>(next);
            response->waitMs = kWaitForever;
            return;
        }
        case Command::kCancel:
            cancelled.push_back(reinterpret_cast<const CancelCommand*>(commandMemory)->what);
            mStep = 0;
            break;
        case Command::kControl:
            control(*reinterpret_cast<const ControlCommand*>(commandMemory),
                    reinterpret_cast<ControlResponse*>(responseMemory));
            break;
        case Command::kToken: {
            const auto* command = reinterpret_cast<const TokenCommand*>(commandMemory);
            auto* response = reinterpret_cast<TokenResponse*>(responseMemory);
            EXPECT_EQ(command->operation, 1u);
            response->result = acceptsTokens ? kOk : 1;
            return;
        }
        case Command::kSetTokenKey: {
            auto* response = reinterpret_cast<SetTokenKeyResponse*>(responseMemory);
            tokenKeysSet++;
            response->key[0] = 7;
            response->keySize = 100;
            return;
        }
    }
    auto* response = reinterpret_cast<StepResponse*>(responseMemory);
    response->next = static_cast<Step>(next);
    response->waitMs = waitMs;
}

}  // namespace gts6lwifi::dualfp
