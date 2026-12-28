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

#include <memory>

#include <aidl/android/hardware/security/secureclock/BnSecureClock.h>
#include <aidl/android/hardware/security/sharedsecret/BnSharedSecret.h>

#include "Conversions.h"
#include "Skeymast.h"

namespace gts6lwifi {

namespace sharedsecret = ::aidl::android::hardware::security::sharedsecret;

// The key for tokens, which the application has for Gatekeeper, the
// fingerprint application and the clock alike
class SharedSecret : public sharedsecret::BnSharedSecret {
  public:
    explicit SharedSecret(std::shared_ptr<skeymast::Skeymast> app);

    ndk::ScopedAStatus getSharedSecretParameters(
            sharedsecret::SharedSecretParameters* params) override;
    ndk::ScopedAStatus computeSharedSecret(
            const std::vector<sharedsecret::SharedSecretParameters>& params,
            std::vector<uint8_t>* sharingCheck) override;

  private:
    const std::shared_ptr<skeymast::Skeymast> mApp;
};

// The application's clock
class SecureClock : public secureclock::BnSecureClock {
  public:
    explicit SecureClock(std::shared_ptr<skeymast::Skeymast> app);

    ndk::ScopedAStatus generateTimeStamp(int64_t challenge,
                                         secureclock::TimeStampToken* token) override;

  private:
    const std::shared_ptr<skeymast::Skeymast> mApp;
};

}  // namespace gts6lwifi
