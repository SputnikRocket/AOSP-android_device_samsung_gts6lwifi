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

#include <aidl/android/hardware/gatekeeper/BnGatekeeper.h>

#include "Skeymast.h"

namespace gts6lwifi {

namespace gatekeeper = ::aidl::android::hardware::gatekeeper;

// Gatekeeper on Samsung's application, which also checks the tokens it gives
class Gatekeeper : public gatekeeper::BnGatekeeper {
  public:
    explicit Gatekeeper(std::shared_ptr<skeymast::Skeymast> app);

    ndk::ScopedAStatus deleteAllUsers() override;
    ndk::ScopedAStatus deleteUser(int32_t uid) override;
    ndk::ScopedAStatus enroll(int32_t uid, const std::vector<uint8_t>& currentPasswordHandle,
                              const std::vector<uint8_t>& currentPassword,
                              const std::vector<uint8_t>& desiredPassword,
                              gatekeeper::GatekeeperEnrollResponse* result) override;
    ndk::ScopedAStatus verify(int32_t uid, int64_t challenge,
                              const std::vector<uint8_t>& enrolledPasswordHandle,
                              const std::vector<uint8_t>& providedPassword,
                              gatekeeper::GatekeeperVerifyResponse* result) override;

  private:
    const std::shared_ptr<skeymast::Skeymast> mApp;
};

}  // namespace gts6lwifi
