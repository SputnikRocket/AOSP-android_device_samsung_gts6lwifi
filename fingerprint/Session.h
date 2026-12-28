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
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <aidl/android/hardware/biometrics/fingerprint/BnSession.h>
#include <aidl/android/hardware/biometrics/fingerprint/ISessionCallback.h>
#include <android-base/thread_annotations.h>

#include "Finger.h"
#include "Light.h"
#include "Lockout.h"
#include "Matcher.h"
#include "Worker.h"

namespace gts6lwifi {

namespace fingerprint = ::aidl::android::hardware::biometrics::fingerprint;
namespace common = ::aidl::android::hardware::biometrics::common;
namespace keymaster = ::aidl::android::hardware::keymaster;

// What all sessions share. The matcher is only for the worker's tasks.
struct Hardware {
    std::shared_ptr<Finger> finger;
    std::shared_ptr<Light> light;
    // The time that tokens are signed with, in milliseconds
    std::function<std::optional<int64_t>()> tokenTime;
    Matcher matcher;
    Worker worker;  // last, for its tasks to end before what they use
};

// A user's session. Android has one at a time, and one operation in it, which
// the worker's thread does.
class Session : public fingerprint::BnSession {
  public:
    Session(std::shared_ptr<Hardware> hardware, Matcher::User user,
            std::shared_ptr<fingerprint::ISessionCallback> callback);

    bool isClosed() const;

    ndk::ScopedAStatus generateChallenge() override;
    ndk::ScopedAStatus revokeChallenge(int64_t challenge) override;
    ndk::ScopedAStatus enroll(const keymaster::HardwareAuthToken& hat,
                              std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus authenticate(int64_t operationId,
                                    std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus detectInteraction(
            std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus enumerateEnrollments() override;
    ndk::ScopedAStatus removeEnrollments(const std::vector<int32_t>& enrollmentIds) override;
    ndk::ScopedAStatus getAuthenticatorId() override;
    ndk::ScopedAStatus invalidateAuthenticatorId() override;
    ndk::ScopedAStatus resetLockout(const keymaster::HardwareAuthToken& hat) override;
    ndk::ScopedAStatus close() override;

    ndk::ScopedAStatus onPointerDown(int32_t pointerId, int32_t x, int32_t y, float minor,
                                     float major) override;
    ndk::ScopedAStatus onPointerUp(int32_t pointerId) override;
    ndk::ScopedAStatus onUiReady() override;

    ndk::ScopedAStatus authenticateWithContext(
            int64_t operationId, const common::OperationContext& context,
            std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus enrollWithContext(
            const keymaster::HardwareAuthToken& hat, const common::OperationContext& context,
            std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus detectInteractionWithContext(
            const common::OperationContext& context,
            std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus onPointerDownWithContext(
            const fingerprint::PointerContext& context) override;
    ndk::ScopedAStatus onPointerUpWithContext(const fingerprint::PointerContext& context) override;
    ndk::ScopedAStatus onContextChanged(const common::OperationContext& context) override;
    ndk::ScopedAStatus onPointerCancelWithContext(
            const fingerprint::PointerContext& context) override;
    ndk::ScopedAStatus setIgnoreDisplayTouches(bool shouldIgnore) override;

    // Of the operation with that number, if it is still the current one
    void cancel(uint64_t operation);

  private:
    ndk::ScopedAStatus post(std::function<void(Session&)> task);
    ndk::ScopedAStatus postCancellable(std::function<void(Session&)> task,
                                       std::shared_ptr<common::ICancellationSignal>* out);

    void endOperation();

    // On the worker's thread
    void doEnroll(const keymaster::HardwareAuthToken& hat);
    void doAuthenticate(int64_t operationId);
    void doDetectInteraction();
    void doRemoveEnrollments(const std::vector<int32_t>& enrollmentIds);
    void doResetLockout(const keymaster::HardwareAuthToken& hat);
    bool tellLockout();
    void tellImage(Matcher::Image image);
    void tellError(Matcher::Outcome outcome);

    std::shared_ptr<Session> self() { return ref<Session>(); }

    const std::shared_ptr<Hardware> mHardware;
    const Matcher::User mUser;
    const std::shared_ptr<fingerprint::ISessionCallback> mCallback;
    Lockout mLockout;  // for the worker's thread

    mutable std::mutex mMutex;
    uint64_t mOperation GUARDED_BY(mMutex) = 0;  // counted, 0 for none so far
    bool mOperationRuns GUARDED_BY(mMutex) = false;
    bool mClosed GUARDED_BY(mMutex) = false;
};

}  // namespace gts6lwifi
