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

#define LOG_TAG "gts6lwifi-fingerprint"

#include "Session.h"

#include <endian.h>

#include <chrono>
#include <cstring>
#include <utility>

#include <aidl/android/hardware/biometrics/common/BnCancellationSignal.h>
#include <android-base/logging.h>
#include <hardware/hw_auth_token.h>

using namespace std::chrono_literals;

namespace gts6lwifi {

using fingerprint::AcquiredInfo;
using fingerprint::Error;
using ndk::ScopedAStatus;

namespace {

// Of a token that is to end a lockout
constexpr auto kMaxTokenAge = 5min;

class CancellationSignal : public common::BnCancellationSignal {
  public:
    CancellationSignal(std::weak_ptr<Session> session, uint64_t operation)
        : mSession(std::move(session)), mOperation(operation) {}

    ScopedAStatus cancel() override {
        if (const auto session = mSession.lock()) session->cancel(mOperation);
        return ScopedAStatus::ok();
    }

  private:
    const std::weak_ptr<Session> mSession;
    const uint64_t mOperation;
};

Matcher::Bytes toBytes(const keymaster::HardwareAuthToken& token) {
    hw_auth_token_t to = {};
    if (token.mac.size() != sizeof(to.hmac)) return {};
    to.challenge = static_cast<uint64_t>(token.challenge);
    to.user_id = static_cast<uint64_t>(token.userId);
    to.authenticator_id = static_cast<uint64_t>(token.authenticatorId);
    to.authenticator_type = htobe32(static_cast<uint32_t>(token.authenticatorType));
    to.timestamp = htobe64(static_cast<uint64_t>(token.timestamp.milliSeconds));
    memcpy(to.hmac, token.mac.data(), sizeof(to.hmac));
    const auto* bytes = reinterpret_cast<const uint8_t*>(&to);
    return {bytes, bytes + sizeof(to)};
}

keymaster::HardwareAuthToken toHardwareAuthToken(const Matcher::Bytes& bytes) {
    hw_auth_token_t from;
    CHECK_EQ(bytes.size(), sizeof(from));
    memcpy(&from, bytes.data(), sizeof(from));
    keymaster::HardwareAuthToken token;
    token.challenge = static_cast<int64_t>(from.challenge);
    token.userId = static_cast<int64_t>(from.user_id);
    token.authenticatorId = static_cast<int64_t>(from.authenticator_id);
    token.authenticatorType = static_cast<keymaster::HardwareAuthenticatorType>(
            be32toh(from.authenticator_type));
    token.timestamp.milliSeconds = static_cast<int64_t>(be64toh(from.timestamp));
    token.mac.assign(std::begin(from.hmac), std::end(from.hmac));
    return token;
}

}  // namespace

Session::Session(std::shared_ptr<Hardware> hardware, Matcher::User user,
                 std::shared_ptr<fingerprint::ISessionCallback> callback)
    : mHardware(std::move(hardware)),
      mUser(std::move(user)),
      mCallback(std::move(callback)),
      mLockout(mUser.storage) {}

bool Session::isClosed() const {
    std::lock_guard lock(mMutex);
    return mClosed;
}

ScopedAStatus Session::post(std::function<void(Session&)> task) {
    if (isClosed()) return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    mHardware->worker.post([session = self(), task = std::move(task)] { task(*session); });
    return ScopedAStatus::ok();
}

ScopedAStatus Session::postCancellable(std::function<void(Session&)> task,
                                       std::shared_ptr<common::ICancellationSignal>* out) {
    uint64_t operation;
    {
        std::lock_guard lock(mMutex);
        if (mClosed || mOperationRuns) return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
        operation = ++mOperation;
        mOperationRuns = true;
    }
    *out = ndk::SharedRefBase::make<CancellationSignal>(self(), operation);
    return post([task = std::move(task)](Session& session) { task(session); });
}

void Session::cancel(uint64_t operation) {
    std::lock_guard lock(mMutex);
    if (mOperationRuns && mOperation == operation) mHardware->finger->stop();
}

// Before Android is told that it ended, as it may start the next one then
void Session::endOperation() {
    std::lock_guard lock(mMutex);
    mOperationRuns = false;
    mHardware->finger->resume();
}

ScopedAStatus Session::generateChallenge() {
    return post([](Session& session) {
        const std::optional<uint64_t> challenge = session.mHardware->matcher.beginEnroll();
        // Android has no error for this. No token can have 0 for one.
        session.mCallback->onChallengeGenerated(static_cast<int64_t>(challenge.value_or(0)));
    });
}

ScopedAStatus Session::revokeChallenge(int64_t challenge) {
    return post([challenge](Session& session) {
        session.mHardware->matcher.endEnroll();
        session.mCallback->onChallengeRevoked(challenge);
    });
}

ScopedAStatus Session::enroll(const keymaster::HardwareAuthToken& hat,
                              std::shared_ptr<common::ICancellationSignal>* out) {
    return postCancellable([hat](Session& session) { session.doEnroll(hat); }, out);
}

ScopedAStatus Session::authenticate(int64_t operationId,
                                    std::shared_ptr<common::ICancellationSignal>* out) {
    return postCancellable([operationId](Session& session) { session.doAuthenticate(operationId); },
                           out);
}

ScopedAStatus Session::detectInteraction(std::shared_ptr<common::ICancellationSignal>* out) {
    return postCancellable([](Session& session) { session.doDetectInteraction(); }, out);
}

ScopedAStatus Session::enumerateEnrollments() {
    return post([](Session& session) {
        const std::vector<uint32_t> fingers = session.mUser.storage.fingers();
        session.mCallback->onEnrollmentsEnumerated({fingers.begin(), fingers.end()});
    });
}

ScopedAStatus Session::removeEnrollments(const std::vector<int32_t>& enrollmentIds) {
    return post([enrollmentIds](Session& session) { session.doRemoveEnrollments(enrollmentIds); });
}

ScopedAStatus Session::getAuthenticatorId() {
    return post([](Session& session) {
        const auto id = session.mHardware->matcher.authenticatorId(session.mUser);
        session.mCallback->onAuthenticatorIdRetrieved(static_cast<int64_t>(id.value_or(0)));
    });
}

ScopedAStatus Session::invalidateAuthenticatorId() {
    // Android asks for it when another sensor gets a new finger or face, and
    // the tablet has no other. The application changes the ID with its own
    // fingers only.
    return post([](Session& session) {
        if (session.mUser.storage.fingers().empty()) {
            session.mCallback->onAuthenticatorIdInvalidated(0);
        } else {
            session.mCallback->onError(Error::UNABLE_TO_PROCESS, 0);
        }
    });
}

ScopedAStatus Session::resetLockout(const keymaster::HardwareAuthToken& hat) {
    return post([hat](Session& session) { session.doResetLockout(hat); });
}

ScopedAStatus Session::close() {
    {
        std::lock_guard lock(mMutex);
        if (mClosed) return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
        mClosed = true;
        // One that wasn't cancelled would keep the next session waiting
        if (mOperationRuns) mHardware->finger->stop();
    }
    mHardware->worker.post([session = self()] { session->mCallback->onSessionClosed(); });
    return ScopedAStatus::ok();
}

ScopedAStatus Session::onPointerDown(int32_t, int32_t, int32_t, float, float) {
    // The display doesn't light the finger yet
    return ScopedAStatus::ok();
}

ScopedAStatus Session::onUiReady() {
    mHardware->finger->lit();
    return ScopedAStatus::ok();
}

ScopedAStatus Session::onPointerUp(int32_t) {
    // The display's spot goes, so the panel can't stay as bright
    mHardware->finger->lifted();
    mHardware->light->turnOff();
    return ScopedAStatus::ok();
}

ScopedAStatus Session::authenticateWithContext(int64_t operationId,
                                               const common::OperationContext&,
                                               std::shared_ptr<common::ICancellationSignal>* out) {
    return authenticate(operationId, out);
}

ScopedAStatus Session::enrollWithContext(const keymaster::HardwareAuthToken& hat,
                                         const common::OperationContext&,
                                         std::shared_ptr<common::ICancellationSignal>* out) {
    return enroll(hat, out);
}

ScopedAStatus Session::detectInteractionWithContext(
        const common::OperationContext&, std::shared_ptr<common::ICancellationSignal>* out) {
    return detectInteraction(out);
}

ScopedAStatus Session::onPointerDownWithContext(const fingerprint::PointerContext&) {
    return ScopedAStatus::ok();
}

ScopedAStatus Session::onPointerUpWithContext(const fingerprint::PointerContext& context) {
    return onPointerUp(context.pointerId);
}

ScopedAStatus Session::onPointerCancelWithContext(const fingerprint::PointerContext& context) {
    return onPointerUp(context.pointerId);
}

ScopedAStatus Session::onContextChanged(const common::OperationContext&) {
    return ScopedAStatus::ok();
}

ScopedAStatus Session::setIgnoreDisplayTouches(bool) {
    // Android handles the touches
    return ScopedAStatus::ok();
}

void Session::tellImage(Matcher::Image image) {
    const AcquiredInfo info = [image] {
        switch (image) {
            case Matcher::Image::kGood:
                return AcquiredInfo::GOOD;
            case Matcher::Image::kPartial:
                return AcquiredInfo::PARTIAL;
            case Matcher::Image::kInsufficient:
                return AcquiredInfo::INSUFFICIENT;
            case Matcher::Image::kDirty:
                return AcquiredInfo::SENSOR_DIRTY;
            case Matcher::Image::kTooSlow:
                return AcquiredInfo::TOO_SLOW;
            case Matcher::Image::kTooFast:
                return AcquiredInfo::TOO_FAST;
            case Matcher::Image::kLiftedTooSoon:
                return AcquiredInfo::LIFT_TOO_SOON;
        }
    }();
    mCallback->onAcquired(info, 0);
}

void Session::tellError(Matcher::Outcome outcome) {
    const Error error = [outcome] {
        switch (outcome) {
            case Matcher::Outcome::kStopped:
                return Error::CANCELED;
            case Matcher::Outcome::kTimedOut:
                return Error::TIMEOUT;
            case Matcher::Outcome::kRefused:
                return Error::UNABLE_TO_PROCESS;
            case Matcher::Outcome::kNoSpace:
                return Error::NO_SPACE;
            case Matcher::Outcome::kDone:
            case Matcher::Outcome::kFailed:
                return Error::HW_UNAVAILABLE;
        }
    }();
    mCallback->onError(error, 0);
}

void Session::doEnroll(const keymaster::HardwareAuthToken& hat) {
    const Matcher::EnrollEvents events = {
            .onImage = [this](Matcher::Image image) { tellImage(image); },
            .onProgress =
                    [this](uint32_t finger, uint32_t remaining) {
                        if (remaining == 0) endOperation();
                        mCallback->onEnrollmentProgress(static_cast<int32_t>(finger),
                                                        static_cast<int32_t>(remaining));
                    },
    };
    const Matcher::Bytes token = toBytes(hat);
    const Matcher::Outcome outcome = token.empty()
                                             ? Matcher::Outcome::kRefused
                                             : mHardware->matcher.enroll(mUser, token, events);
    if (outcome == Matcher::Outcome::kDone) return;
    endOperation();
    tellError(outcome);
}

bool Session::tellLockout() {
    const Lockout::State state = mLockout.state();
    if (state == Lockout::State::kNone) return false;
    endOperation();
    if (state == Lockout::State::kPermanent) {
        mCallback->onLockoutPermanent();
        return true;
    }

    const std::chrono::milliseconds remaining = mLockout.remaining();
    mCallback->onLockoutTimed(remaining.count());
    mHardware->worker.post(
            [session = self()] {
                // Another session, or a later pause, has its own
                if (!session->isClosed() &&
                    session->mLockout.state() == Lockout::State::kNone) {
                    session->mCallback->onLockoutCleared();
                }
            },
            Worker::Clock::now() + remaining);
    return true;
}

void Session::doAuthenticate(int64_t operationId) {
    if (tellLockout()) return;

    bool isMatched = false;
    const Matcher::IdentifyEvents events = {
            .onStart = [this] { mCallback->onAcquired(AcquiredInfo::START, 0); },
            .onImage = [this](Matcher::Image image) { tellImage(image); },
            .onMatch =
                    [&](uint32_t finger, const Matcher::Bytes& token) {
                        isMatched = true;
                        mLockout.clear();
                        endOperation();
                        tellImage(Matcher::Image::kGood);
                        fingerprint::AuthenticateSuccess success;
                        success.enrollmentId = static_cast<int32_t>(finger);
                        success.hat = toHardwareAuthToken(token);
                        mCallback->onAuthenticationSucceededWithResult(success);
                    },
            .onMismatch =
                    [this] {
                        mLockout.addFailure();
                        tellImage(Matcher::Image::kGood);
                        mCallback->onAuthenticationFailed();
                        return mLockout.state() == Lockout::State::kNone;
                    },
    };
    const Matcher::Outcome outcome =
            mHardware->matcher.identify(mUser, static_cast<uint64_t>(operationId), events);
    if (isMatched) return;
    if (outcome == Matcher::Outcome::kDone && tellLockout()) return;
    endOperation();
    tellError(outcome);
}

void Session::doDetectInteraction() {
    bool isDetected = false;
    const auto detected = [&] {
        isDetected = true;
        endOperation();
        tellImage(Matcher::Image::kGood);
        mCallback->onInteractionDetected();
    };
    // Any finger will do. Whose it is stays here.
    const Matcher::IdentifyEvents events = {
            .onStart = [this] { mCallback->onAcquired(AcquiredInfo::START, 0); },
            .onImage = [this](Matcher::Image image) { tellImage(image); },
            .onMatch = [&](uint32_t, const Matcher::Bytes&) { detected(); },
            .onMismatch =
                    [&] {
                        detected();
                        return false;
                    },
    };
    const Matcher::Outcome outcome = mHardware->matcher.identify(mUser, 0, events);
    if (isDetected) return;
    endOperation();
    tellError(outcome);
}

void Session::doRemoveEnrollments(const std::vector<int32_t>& enrollmentIds) {
    for (int32_t id : enrollmentIds) {
        const bool isFinger = id > 0 && id <= static_cast<int32_t>(UserStorage::kMaxFingers);
        if (isFinger && !mUser.storage.removeTemplate(static_cast<uint32_t>(id))) {
            mCallback->onError(Error::UNABLE_TO_REMOVE, 0);
            return;
        }
    }
    if (mUser.storage.fingers().empty()) mUser.storage.removeSecureId();
    mCallback->onEnrollmentsRemoved(enrollmentIds);
}

void Session::doResetLockout(const keymaster::HardwareAuthToken& hat) {
    const Matcher::Bytes token = toBytes(hat);
    const std::optional<int64_t> now = mHardware->tokenTime();
    const bool isRecent =
            now && std::chrono::milliseconds(*now - hat.timestamp.milliSeconds) <= kMaxTokenAge;
    if (token.empty() || !isRecent ||
        mHardware->matcher.checkToken(mUser, token) != Matcher::Outcome::kDone) {
        LOG(ERROR) << "a lockout can't end with this token";
        mCallback->onError(Error::UNABLE_TO_PROCESS, 0);
        return;
    }
    mLockout.clear();
    mCallback->onLockoutCleared();
}

}  // namespace gts6lwifi
