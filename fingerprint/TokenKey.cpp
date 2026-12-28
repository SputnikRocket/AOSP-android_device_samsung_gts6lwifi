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

#define LOG_TAG "gts6lwifi-token-key"

#include "TokenKey.h"

#include <cstring>
#include <span>
#include <string_view>

#include <android-base/logging.h>

namespace gts6lwifi {

namespace {

using Bytes = std::vector<uint8_t>;

constexpr uint32_t kWrapKey = 0x203;
constexpr std::string_view kAuthhat = "authhat";

// skeymast's answer is this same message, with the output and the result
struct alignas(64) __attribute__((packed)) WrapKeyMessage {
    uint32_t command;
    uint32_t inputSize;
    uint32_t outputSize;
    uint32_t result;
    uint8_t input[0xa000];
    uint8_t output[0xa000];
};
static_assert(sizeof(WrapKeyMessage) == 0x14040);

// What stock's library sends, with the response behind it
constexpr size_t kWrapKeyCommandSize = 0x14080;
constexpr size_t kWrapKeyResponseSize = 0x40;

constexpr uint32_t kUnwrapKey = 1;
constexpr uint32_t kWrapForFingerprint = 2;
constexpr uint32_t kForDualfp = 2;  // securefp is 1
constexpr size_t kAuthhatBufferSize = 0x800;

struct alignas(64) __attribute__((packed)) UnwrapKeyCommand {
    uint32_t command;
    uint8_t key[1000];
    uint32_t keySize;
};
static_assert(sizeof(UnwrapKeyCommand) == 0x400);

struct alignas(64) __attribute__((packed)) UnwrapKeyResponse {
    uint32_t result;
};

struct alignas(64) __attribute__((packed)) WrapForFingerprintCommand {
    uint32_t command;
    uint32_t application;
};

struct alignas(64) __attribute__((packed)) WrapForFingerprintResponse {
    uint8_t key[1000];
    uint32_t keySize;
    uint32_t result;
};
static_assert(sizeof(WrapForFingerprintResponse) == 0x400);

std::optional<Bytes> fetchFromKeymaster(TrustedApp& app) {
    std::span<uint8_t> memory = app.command(kWrapKeyCommandSize);
    if (memory.empty()) return std::nullopt;
    auto* message = reinterpret_cast<WrapKeyMessage*>(memory.data());
    message->command = kWrapKey;
    message->inputSize = kAuthhat.size() + 1;
    message->outputSize = sizeof(message->output);
    memcpy(message->input, kAuthhat.data(), kAuthhat.size());

    std::span<const uint8_t> answer = app.sendForAnswerOverCommand(kWrapKeyResponseSize);
    if (answer.size() < sizeof(WrapKeyMessage)) return std::nullopt;
    const auto* response = reinterpret_cast<const WrapKeyMessage*>(answer.data());
    if (response->result != 0 || response->outputSize == 0 ||
        response->outputSize > sizeof(UnwrapKeyCommand::key)) {
        LOG(ERROR) << "skeymast gave no key: " << response->result;
        return std::nullopt;
    }
    return Bytes(response->output, response->output + response->outputSize);
}

std::optional<Bytes> convertInAuthhat(TrustedApp& app, const Bytes& key) {
    std::span<uint8_t> memory = app.command(sizeof(UnwrapKeyCommand));
    if (memory.empty()) return std::nullopt;
    auto* unwrap = reinterpret_cast<UnwrapKeyCommand*>(memory.data());
    unwrap->command = kUnwrapKey;
    memcpy(unwrap->key, key.data(), key.size());
    unwrap->keySize = static_cast<uint32_t>(key.size());
    std::span<const uint8_t> answer = app.send(sizeof(UnwrapKeyResponse));
    if (answer.empty()) return std::nullopt;
    const uint32_t result = reinterpret_cast<const UnwrapKeyResponse*>(answer.data())->result;
    if (result != 0) {
        LOG(ERROR) << "authhat refused the key: " << result;
        return std::nullopt;
    }

    memory = app.command(sizeof(WrapForFingerprintCommand));
    if (memory.empty()) return std::nullopt;
    auto* wrap = reinterpret_cast<WrapForFingerprintCommand*>(memory.data());
    wrap->command = kWrapForFingerprint;
    wrap->application = kForDualfp;
    answer = app.send(sizeof(WrapForFingerprintResponse));
    if (answer.empty()) return std::nullopt;
    const auto* wrapped = reinterpret_cast<const WrapForFingerprintResponse*>(answer.data());
    if (wrapped->result != 0 || wrapped->keySize == 0 || wrapped->keySize > sizeof(wrapped->key)) {
        LOG(ERROR) << "authhat gave no key: " << wrapped->result;
        return std::nullopt;
    }
    return Bytes(wrapped->key, wrapped->key + wrapped->keySize);
}

}  // namespace

TokenKey TokenKey::create() {
    return TokenKey(
            [] {
                return QseecomApp::open("skeymast", kWrapKeyCommandSize + kWrapKeyResponseSize);
            },
            [] { return QseecomApp::open("authhat", kAuthhatBufferSize); });
}

std::optional<Bytes> TokenKey::fetch() const {
    const std::unique_ptr<TrustedApp> keymaster = mKeymaster();
    const std::unique_ptr<TrustedApp> authhat = mAuthhat();
    if (!keymaster || !authhat) {
        LOG(ERROR) << (keymaster ? "authhat" : "skeymast") << " isn't loaded";
        return std::nullopt;
    }
    const std::optional<Bytes> key = fetchFromKeymaster(*keymaster);
    return key ? convertInAuthhat(*authhat, *key) : std::nullopt;
}

}  // namespace gts6lwifi
