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

#define LOG_TAG "gts6lwifi-dualfp"

#include "Dualfp.h"

#include <algorithm>
#include <cstring>

#include <android-base/logging.h>

namespace gts6lwifi::dualfp {

namespace {

// 7 for every sensor stock's library knows
constexpr uint32_t kEnrollMode = 7;

// Of a token for a new finger, or for a user whose password changed
constexpr uint32_t kCheckForEnroll = 1;

// Copies what fits, and returns how much that was: nothing, if it is too long
template <size_t kSize>
uint32_t copy(uint8_t (&to)[kSize], std::span<const uint8_t> from) {
    if (from.empty() || from.size() > kSize) return 0;
    memcpy(to, from.data(), from.size());
    return static_cast<uint32_t>(from.size());
}

// With the zero at the end that the command's memory has already
template <size_t kSize>
void copy(char (&to)[kSize], std::string_view from) {
    memcpy(to, from.data(), std::min(from.size(), kSize - 1));
}

template <size_t kSize>
Bytes bytes(const uint8_t (&from)[kSize], uint32_t size) {
    return size <= kSize ? Bytes(from, from + size) : Bytes();
}

template <typename Response>
Answer toAnswer(const Response& response) {
    return {.result = response.result, .next = response.next, .waitMs = response.waitMs};
}

}  // namespace

std::unique_ptr<Dualfp> Dualfp::create() {
    return std::make_unique<Dualfp>([] { return QseecomApp::open("dualfp", kBufferSize); });
}

bool Dualfp::open() {
    if (!mApp) mApp = mOpener();
    return mApp != nullptr;
}

template <typename Message>
Message* Dualfp::command(Command command) {
    if (!mApp) return nullptr;
    std::span<uint8_t> memory = mApp->command(sizeof(Message));
    if (memory.empty()) return nullptr;
    auto* message = reinterpret_cast<Message*>(memory.data());
    message->command = command;
    return message;
}

template <typename Response>
const Response* Dualfp::send() {
    std::span<const uint8_t> answer = mApp->send(sizeof(Response));
    if (answer.empty()) {
        // The next open() finds the application if it was loaded again
        mApp.reset();
        return nullptr;
    }
    return reinterpret_cast<const Response*>(answer.data());
}

template <typename Response>
Answer Dualfp::sendStep() {
    const auto* response = send<Response>();
    return response ? toAnswer(*response) : Answer();
}

Prepared Dualfp::prepare(Step step, std::span<const uint8_t> calibration) {
    auto* message = command<PrepareCommand>(Command::kPrepare);
    if (!message) return {};
    message->step = step;
    message->calibrationSize = copy(message->calibration, calibration);

    const auto* response = send<PrepareResponse>();
    if (!response) return {};
    return {toAnswer(*response), bytes(response->calibration, response->calibrationSize)};
}

Answer Dualfp::startEnroll(Step step, const User& user, uint32_t finger) {
    auto* message = command<EnrollStartCommand>(Command::kEnrollStart);
    if (!message) return {};
    message->step = step;
    copy(message->user, user.name);
    message->finger = finger;
    message->mode = kEnrollMode;
    copy(message->path, user.path);
    return sendStep<StepResponse>();
}

EnrollCapture Dualfp::captureEnroll() {
    auto* message = command<StepCommand>(Command::kEnrollCapture);
    if (!message) return {};
    message->step = Step::kStart;

    const auto* response = send<EnrollCaptureResponse>();
    if (!response) return {};
    return {toAnswer(*response), response->image, response->progress,
            bytes(response->fingerTemplate, response->templateSize)};
}

Answer Dualfp::finishEnroll() {
    auto* message = command<StepCommand>(Command::kEnrollFinish);
    if (!message) return {};
    message->step = Step::kStart;
    return sendStep<FinishResponse>();
}

Answer Dualfp::startIdentify(const User& user, uint32_t piece,
                             std::span<const uint8_t> templates, const Identity& identity) {
    auto* message = command<IdentifyStartCommand>(Command::kIdentifyStart);
    if (!message) return {};
    message->step = Step::kStart;
    message->piece = piece;
    copy(message->user, user.name);
    message->templatesSize = copy(message->templates, templates);
    message->secureIdSize = copy(message->secureId, identity.secureId);
    copy(message->token, identity.token);
    copy(message->path, user.path);
    return sendStep<IdentifyStartResponse>();
}

IdentifyCapture Dualfp::captureIdentify() {
    auto* message = command<StepCommand>(Command::kIdentifyCapture);
    if (!message) return {};
    message->step = Step::kStart;

    const auto* response = send<IdentifyCaptureResponse>();
    if (!response) return {};
    IdentifyCapture capture = {
            toAnswer(*response), response->image, response->finger,
            bytes(response->fingerTemplate, response->templateSize), {}};
    if (response->tokenIsSigned == 1) capture.token = bytes(response->token, kTokenSize);
    return capture;
}

Answer Dualfp::finishIdentify() {
    auto* message = command<StepCommand>(Command::kIdentifyFinish);
    if (!message) return {};
    message->step = Step::kStart;
    return sendStep<FinishResponse>();
}

void Dualfp::cancel(uint32_t what) {
    auto* message = command<CancelCommand>(Command::kCancel);
    if (!message) return;
    message->what = what;
    send<StepResponse>();
}

uint32_t Dualfp::control(Control control, std::string_view user, std::span<const uint8_t> data,
                         Bytes* answer) {
    auto* message = command<ControlCommand>(Command::kControl);
    if (!message) return kNoAnswer;
    message->control = control;
    copy(message->user, user);
    message->dataSize = copy(message->data, data);
    if (answer) {
        // The application finds here how much it may write
        std::span<uint8_t> memory = mApp->response(sizeof(ControlResponse));
        if (memory.empty()) return kNoAnswer;
        reinterpret_cast<ControlResponse*>(memory.data())->dataSize =
                static_cast<uint32_t>(std::min(answer->size(), kMaxControlData));
    }

    const auto* response = send<ControlResponse>();
    if (!response) return kNoAnswer;
    if (answer) {
        *answer = response->dataSize <= answer->size()
                          ? bytes(response->data, response->dataSize)
                          : Bytes();
    }
    return response->result;
}

uint32_t Dualfp::checkToken(std::span<const uint8_t> token, Bytes* secureId) {
    auto* message = command<TokenCommand>(Command::kToken);
    if (!message) return kNoAnswer;
    copy(message->token, token);
    message->operation = kCheckForEnroll;
    message->secureIdSize = copy(message->secureId, *secureId);

    const auto* response = send<TokenResponse>();
    if (!response) return kNoAnswer;
    *secureId = bytes(response->secureId, response->secureIdSize);
    return response->result;
}

uint32_t Dualfp::setTokenKey(std::span<const uint8_t> key, Bytes* restorable) {
    auto* message = command<SetTokenKeyCommand>(Command::kSetTokenKey);
    if (!message) return kNoAnswer;
    message->keySize = copy(message->key, key);

    const auto* response = send<SetTokenKeyResponse>();
    if (!response) return kNoAnswer;
    *restorable = bytes(response->key, response->keySize);
    return response->result;
}

}  // namespace gts6lwifi::dualfp
