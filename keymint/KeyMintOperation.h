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
#include <mutex>

#include <aidl/android/hardware/security/keymint/BnKeyMintOperation.h>
#include <android-base/thread_annotations.h>

#include "Conversions.h"
#include "Skeymast.h"

namespace gts6lwifi {

// An operation that the application has begun
class KeyMintOperation : public keymint::BnKeyMintOperation {
  public:
    KeyMintOperation(std::shared_ptr<skeymast::Skeymast> app, uint64_t handle);
    ~KeyMintOperation() override;

    ndk::ScopedAStatus updateAad(
            const std::vector<uint8_t>& input,
            const std::optional<keymint::HardwareAuthToken>& authToken,
            const std::optional<secureclock::TimeStampToken>& timeStampToken) override;
    ndk::ScopedAStatus update(const std::vector<uint8_t>& input,
                              const std::optional<keymint::HardwareAuthToken>& authToken,
                              const std::optional<secureclock::TimeStampToken>& timeStampToken,
                              std::vector<uint8_t>* output) override;
    ndk::ScopedAStatus finish(const std::optional<std::vector<uint8_t>>& input,
                              const std::optional<std::vector<uint8_t>>& signature,
                              const std::optional<keymint::HardwareAuthToken>& authToken,
                              const std::optional<secureclock::TimeStampToken>& timeStampToken,
                              const std::optional<std::vector<uint8_t>>& confirmationToken,
                              std::vector<uint8_t>* output) override;
    ndk::ScopedAStatus abort() override;

  private:
    using Data = skeymast::Request::Data;

    // Sends an update or a finish. An error ends the operation.
    std::optional<skeymast::Response> send(const skeymast::Request& request) REQUIRES(mLock);
    // Passes the data on, in pieces, and leaves in it what the application
    // doesn't take yet
    ndk::ScopedAStatus updateAll(Data* data, const skeymast::Params& params,
                                 std::vector<uint8_t>* output) REQUIRES(mLock);

    const std::shared_ptr<skeymast::Skeymast> mApp;
    const uint64_t mHandle;
    std::mutex mLock;
    bool mActive GUARDED_BY(mLock) = true;
    // Data that the application hasn't taken yet
    std::vector<uint8_t> mPending GUARDED_BY(mLock);
};

}  // namespace gts6lwifi
