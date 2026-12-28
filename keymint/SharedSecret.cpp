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

#define LOG_TAG "gts6lwifi-keymint"

#include "SharedSecret.h"

#include <utility>

#include <android-base/logging.h>

namespace gts6lwifi {

using keymint::ErrorCode;
using ndk::ScopedAStatus;
using sharedsecret::SharedSecretParameters;
using skeymast::Bytes;
using skeymast::Response;

namespace {

Bytes toBytes(const SharedSecretParameters& params) {
    Bytes bytes = params.seed;
    bytes.insert(bytes.end(), params.nonce.begin(), params.nonce.end());
    return bytes;
}

}  // namespace

SharedSecret::SharedSecret(std::shared_ptr<skeymast::Skeymast> app) : mApp(std::move(app)) {}

ScopedAStatus SharedSecret::getSharedSecretParameters(SharedSecretParameters* params) {
    std::optional<Response> response =
            mApp->call({.command = skeymast::kGetHmacSharingParameters});
    if (!response || response->error) return toStatus(response);
    params->seed = std::move(response->bin0);
    params->nonce = std::move(response->bin1);
    return ScopedAStatus::ok();
}

ScopedAStatus SharedSecret::computeSharedSecret(const std::vector<SharedSecretParameters>& params,
                                                std::vector<uint8_t>* sharingCheck) {
    if (params.empty()) return toStatus(ErrorCode::INVALID_ARGUMENT);
    if (params.size() > 2) {
        LOG(ERROR) << "the application shares with one other, not with " << params.size() - 1;
        return toStatus(ErrorCode::INVALID_ARGUMENT);
    }

    const Bytes first = toBytes(params.front());
    const Bytes second = params.size() > 1 ? toBytes(params.back()) : Bytes();
    skeymast::Request request = {.command = skeymast::kComputeSharedHmac, .bin0 = first};
    if (!second.empty()) request.bin1 = second;
    std::optional<Response> response = mApp->call(request);
    if (!response || response->error) return toStatus(response);
    *sharingCheck = std::move(response->bin0);
    return ScopedAStatus::ok();
}

SecureClock::SecureClock(std::shared_ptr<skeymast::Skeymast> app) : mApp(std::move(app)) {}

ScopedAStatus SecureClock::generateTimeStamp(int64_t challenge,
                                             secureclock::TimeStampToken* token) {
    const std::optional<Response> response = mApp->call({
            .command = skeymast::kVerifyAuthorization,
            .long0 = static_cast<uint64_t>(challenge),
            .params = skeymast::Params{},
    });
    if (!response || response->error) return toStatus(response);

    std::optional<skeymast::VerificationToken> verification =
            skeymast::decodeVerificationToken(response->bin0);
    if (!verification) return toStatus(ErrorCode::UNKNOWN_ERROR);
    token->challenge = static_cast<int64_t>(verification->challenge);
    token->timestamp.milliSeconds = static_cast<int64_t>(verification->timestamp);
    token->mac = std::move(verification->mac);
    return ScopedAStatus::ok();
}

}  // namespace gts6lwifi
