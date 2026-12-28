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

#define LOG_TAG "gts6lwifi-gatekeeper"

#include "Gatekeeper.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>

#include <android-base/logging.h>

#include "Conversions.h"

namespace gts6lwifi {

using gatekeeper::GatekeeperEnrollResponse;
using gatekeeper::GatekeeperVerifyResponse;
using ndk::ScopedAStatus;
using skeymast::Bytes;
using skeymast::Response;

namespace {

// AOSP's password_handle_t: a version, the user's secure ID and what the
// application checks by itself
constexpr size_t kHandleSize = 58;
constexpr size_t kHandleSecureUserId = 1;

ScopedAStatus error(int32_t code) {
    return ScopedAStatus::fromServiceSpecificError(code);
}

int32_t timeoutMs(const Response& response) {
    constexpr uint64_t kMax = std::numeric_limits<int32_t>::max();
    return static_cast<int32_t>(std::min(response.long0, kMax));
}

// Whether the call was refused only because of the ones before it
bool isTooSoon(const std::optional<Response>& response) {
    return response && response->error && response->long0 > 0;
}

ScopedAStatus failure(const std::optional<Response>& response) {
    // Skeymast has logged that there is none
    if (response) LOG(WARNING) << "refused: " << response->error;
    return error(Gatekeeper::ERROR_GENERAL_FAILURE);
}

}  // namespace

Gatekeeper::Gatekeeper(std::shared_ptr<skeymast::Skeymast> app) : mApp(std::move(app)) {}

ScopedAStatus Gatekeeper::deleteAllUsers() {
    return error(ERROR_NOT_IMPLEMENTED);
}

ScopedAStatus Gatekeeper::deleteUser(int32_t) {
    return error(ERROR_NOT_IMPLEMENTED);
}

ScopedAStatus Gatekeeper::enroll(int32_t uid, const std::vector<uint8_t>& currentPasswordHandle,
                                 const std::vector<uint8_t>& currentPassword,
                                 const std::vector<uint8_t>& desiredPassword,
                                 GatekeeperEnrollResponse* result) {
    if (desiredPassword.empty() ||
        (!currentPasswordHandle.empty() && currentPasswordHandle.size() != kHandleSize)) {
        return error(ERROR_GENERAL_FAILURE);
    }

    std::optional<Response> response = mApp->call({
            .command = skeymast::kEnroll,
            .int0 = static_cast<uint32_t>(uid),
            .bin0 = currentPassword,
            .bin1 = desiredPassword,
            .key = currentPasswordHandle,
    });
    if (isTooSoon(response)) {
        *result = {ERROR_RETRY_TIMEOUT, timeoutMs(*response), 0, {}};
        return ScopedAStatus::ok();
    }
    if (!response || response->error || response->bin0.size() != kHandleSize) {
        return failure(response);
    }

    int64_t secureUserId;
    memcpy(&secureUserId, response->bin0.data() + kHandleSecureUserId, sizeof(secureUserId));
    *result = {STATUS_OK, 0, secureUserId, std::move(response->bin0)};
    return ScopedAStatus::ok();
}

ScopedAStatus Gatekeeper::verify(int32_t uid, int64_t challenge,
                                 const std::vector<uint8_t>& enrolledPasswordHandle,
                                 const std::vector<uint8_t>& providedPassword,
                                 GatekeeperVerifyResponse* result) {
    if (enrolledPasswordHandle.size() != kHandleSize) return error(ERROR_GENERAL_FAILURE);

    const std::optional<Response> response = mApp->call({
            .command = skeymast::kVerify,
            .int0 = static_cast<uint32_t>(uid),
            .long0 = static_cast<uint64_t>(challenge),
            .bin0 = providedPassword,
            .key = enrolledPasswordHandle,
    });
    if (isTooSoon(response)) {
        *result = {ERROR_RETRY_TIMEOUT, timeoutMs(*response), {}};
        return ScopedAStatus::ok();
    }
    if (!response || response->error) return failure(response);

    std::optional<keymint::HardwareAuthToken> token = toHardwareAuthToken(response->bin0);
    if (!token) return failure(response);
    const int32_t status = response->int0 ? int32_t{STATUS_REENROLL} : int32_t{STATUS_OK};
    *result = {status, 0, std::move(*token)};
    return ScopedAStatus::ok();
}

}  // namespace gts6lwifi
