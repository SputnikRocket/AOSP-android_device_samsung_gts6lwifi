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

#include "Conversions.h"

#include <algorithm>
#include <iterator>
#include <cstring>

#include <KeyMintUtils.h>
#include <endian.h>
#include <hardware/hw_auth_token.h>
#include <hardware/keymaster_defs.h>

namespace gts6lwifi {

using keymint::ErrorCode;
using keymint::KeyCharacteristics;
using keymint::SecurityLevel;
using keymint::km_utils::kmParam2Aidl;
using keymint::km_utils::KmParamSet;
using skeymast::Param;
using skeymast::Params;

namespace {

// Samsung numbers its own tags from here on
constexpr uint32_t kFirstPrivateTag = 2000;

// What stock reports as enforced by the application
bool isHardwareEnforced(uint32_t tag) {
    switch (static_cast<keymaster_tag_t>(tag)) {
        case KM_TAG_PURPOSE:
        case KM_TAG_ALGORITHM:
        case KM_TAG_KEY_SIZE:
        case KM_TAG_BLOCK_MODE:
        case KM_TAG_DIGEST:
        case KM_TAG_PADDING:
        case KM_TAG_CALLER_NONCE:
        case KM_TAG_MIN_MAC_LENGTH:
        case KM_TAG_EC_CURVE:
        case KM_TAG_RSA_PUBLIC_EXPONENT:
        case KM_TAG_INCLUDE_UNIQUE_ID:
        case KM_TAG_BOOTLOADER_ONLY:
        case KM_TAG_ROLLBACK_RESISTANCE:
        case KM_TAG_MIN_SECONDS_BETWEEN_OPS:
        case KM_TAG_MAX_USES_PER_BOOT:
        case KM_TAG_USER_SECURE_ID:
        case KM_TAG_NO_AUTH_REQUIRED:
        case KM_TAG_USER_AUTH_TYPE:
        case KM_TAG_AUTH_TIMEOUT:
        case KM_TAG_TRUSTED_USER_PRESENCE_REQUIRED:
        case KM_TAG_TRUSTED_CONFIRMATION_REQUIRED:
        case KM_TAG_ORIGIN:
        case KM_TAG_OS_VERSION:
        case KM_TAG_OS_PATCHLEVEL:
        case KM_TAG_VENDOR_PATCHLEVEL:
        case KM_TAG_BOOT_PATCHLEVEL:
            return true;
        default:
            return false;
    }
}

// Not a characteristic of a key that Android is to see
bool isHidden(uint32_t tag) {
    switch (static_cast<keymaster_tag_t>(tag)) {
        case KM_TAG_APPLICATION_ID:
        case KM_TAG_APPLICATION_DATA:
        case KM_TAG_ROOT_OF_TRUST:
        // KeyMint has no such tag
        case KM_TAG_BLOB_USAGE_REQUIREMENTS:
            return true;
        default:
            return keymaster_tag_mask_type(static_cast<keymaster_tag_t>(tag)) >= kFirstPrivateTag;
    }
}

}  // namespace

ndk::ScopedAStatus toStatus(ErrorCode error) {
    if (error == ErrorCode::OK) return ndk::ScopedAStatus::ok();
    return ndk::ScopedAStatus::fromServiceSpecificError(static_cast<int32_t>(error));
}

ndk::ScopedAStatus toStatus(const std::optional<skeymast::Response>& response) {
    if (!response) return toStatus(ErrorCode::SECURE_HW_COMMUNICATION_FAILED);
    // Beyond keymaster's errors are Samsung's own
    const bool known = response->error >= KM_ERROR_UNIMPLEMENTED && response->error <= KM_ERROR_OK;
    return toStatus(known ? static_cast<ErrorCode>(response->error) : ErrorCode::UNKNOWN_ERROR);
}

Params toParams(const KeyParameters& parameters) {
    const KmParamSet set(parameters);
    Params params;
    params.reserve(set.length);
    for (size_t i = 0; i < set.length; i++) {
        const keymaster_key_param_t& from = set.params[i];
        switch (keymaster_tag_get_type(from.tag)) {
            case KM_ENUM:
            case KM_ENUM_REP:
                params.push_back(Param::of(from.tag, from.enumerated));
                break;
            case KM_UINT:
            case KM_UINT_REP:
                params.push_back(Param::of(from.tag, from.integer));
                break;
            case KM_ULONG:
            case KM_ULONG_REP:
                params.push_back(Param::of(from.tag, from.long_integer));
                break;
            case KM_DATE:
                params.push_back(Param::of(from.tag, from.date_time));
                break;
            case KM_BOOL:
                params.push_back(Param::of(from.tag, from.boolean));
                break;
            case KM_BIGNUM:
            case KM_BYTES:
                params.push_back(Param::of(
                        from.tag, skeymast::Bytes(from.blob.data,
                                                  from.blob.data + from.blob.data_length)));
                break;
            case KM_INVALID:
                break;
        }
    }
    return params;
}

KeyParameters toKeyParameters(const Params& params) {
    KeyParameters parameters;
    parameters.reserve(params.size());
    for (const Param& from : params) {
        const auto tag = static_cast<keymaster_tag_t>(from.tag);
        keymaster_key_param_t to = {};
        switch (keymaster_tag_get_type(tag)) {
            case KM_ENUM:
            case KM_ENUM_REP:
                to = keymaster_param_enum(tag, static_cast<uint32_t>(from.number));
                break;
            case KM_UINT:
            case KM_UINT_REP:
                to = keymaster_param_int(tag, static_cast<uint32_t>(from.number));
                break;
            case KM_ULONG:
            case KM_ULONG_REP:
                to = keymaster_param_long(tag, from.number);
                break;
            case KM_DATE:
                to = keymaster_param_date(tag, from.number);
                break;
            case KM_BOOL:
                if (!from.number) continue;
                to = keymaster_param_bool(tag);
                break;
            case KM_BIGNUM:
            case KM_BYTES:
                to = keymaster_param_blob(tag, from.blob.data(), from.blob.size());
                break;
            default:
                continue;
        }
        parameters.push_back(kmParam2Aidl(to));
    }
    return parameters;
}

std::vector<KeyCharacteristics> toCharacteristics(const Params& params) {
    Params hardware, keystore;
    for (const Param& param : params) {
        if (isHidden(param.tag)) continue;
        (isHardwareEnforced(param.tag) ? hardware : keystore).push_back(param);
    }
    // The application has no parameter for it, and only takes this one
    if (std::ranges::find(hardware, Param::of(KM_TAG_PADDING, KM_PAD_RSA_OAEP)) !=
        hardware.end()) {
        hardware.push_back(Param::of(KM_TAG_RSA_OAEP_MGF_DIGEST, KM_DIGEST_SHA1));
    }

    std::vector<KeyCharacteristics> characteristics = {
            {SecurityLevel::TRUSTED_ENVIRONMENT, toKeyParameters(hardware)}};
    if (!keystore.empty()) {
        characteristics.push_back({SecurityLevel::KEYSTORE, toKeyParameters(keystore)});
    }
    return characteristics;
}

skeymast::Bytes toBytes(const keymint::HardwareAuthToken& token) {
    return keymint::km_utils::authToken2AidlVec(token);
}

std::optional<keymint::HardwareAuthToken> toHardwareAuthToken(std::span<const uint8_t> bytes) {
    hw_auth_token_t from;
    if (bytes.size() != sizeof(from)) return std::nullopt;
    memcpy(&from, bytes.data(), sizeof(from));
    if (from.version != HW_AUTH_TOKEN_VERSION) return std::nullopt;

    keymint::HardwareAuthToken token;
    token.challenge = static_cast<int64_t>(from.challenge);
    token.userId = static_cast<int64_t>(from.user_id);
    token.authenticatorId = static_cast<int64_t>(from.authenticator_id);
    token.authenticatorType =
            static_cast<keymint::HardwareAuthenticatorType>(be32toh(from.authenticator_type));
    token.timestamp.milliSeconds = static_cast<int64_t>(be64toh(from.timestamp));
    token.mac.assign(std::begin(from.hmac), std::end(from.hmac));
    return token;
}

std::optional<skeymast::Bytes> toBytes(const secureclock::TimeStampToken& token) {
    return skeymast::encode(skeymast::VerificationToken{
            .challenge = static_cast<uint64_t>(token.challenge),
            .timestamp = static_cast<uint64_t>(token.timestamp.milliSeconds),
            .mac = token.mac,
    });
}

}  // namespace gts6lwifi
