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
#include <optional>
#include <vector>

#include <aidl/android/hardware/security/keymint/ErrorCode.h>
#include <aidl/android/hardware/security/keymint/HardwareAuthToken.h>
#include <aidl/android/hardware/security/keymint/KeyCharacteristics.h>
#include <aidl/android/hardware/security/keymint/KeyParameter.h>
#include <aidl/android/hardware/security/secureclock/TimeStampToken.h>
#include <android/binder_auto_utils.h>

#include "Messages.h"

namespace gts6lwifi {

namespace keymint = ::aidl::android::hardware::security::keymint;
namespace secureclock = ::aidl::android::hardware::security::secureclock;

using KeyParameters = std::vector<keymint::KeyParameter>;

ndk::ScopedAStatus toStatus(keymint::ErrorCode error);
// The status for a response of the application, or for none
ndk::ScopedAStatus toStatus(const std::optional<skeymast::Response>& response);

skeymast::Params toParams(const KeyParameters& parameters);
KeyParameters toKeyParameters(const skeymast::Params& params);

// Splits a key's parameters, as the application returns them, by who enforces
// them
std::vector<keymint::KeyCharacteristics> toCharacteristics(const skeymast::Params& params);

skeymast::Bytes toBytes(const keymint::HardwareAuthToken& token);
std::optional<keymint::HardwareAuthToken> toHardwareAuthToken(std::span<const uint8_t> token);
std::optional<skeymast::Bytes> toBytes(const secureclock::TimeStampToken& token);

}  // namespace gts6lwifi
