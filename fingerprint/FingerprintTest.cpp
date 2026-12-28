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

#include <endian.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <aidl/android/hardware/biometrics/fingerprint/BnSessionCallback.h>
#include <android-base/file.h>
#include <gtest/gtest.h>

#include "FakeDualfp.h"
#include "Fingerprint.h"
#include "TokenKey.h"

using namespace std::chrono_literals;

namespace gts6lwifi {

using android::base::ReadFileToString;
using android::base::WriteStringToFile;
using dualfp::FakeDualfp;
using fingerprint::AcquiredInfo;
using fingerprint::Error;
using ndk::ScopedAStatus;

namespace {

class FakeSensor : public Sensor {
  public:
    explicit FakeSensor(bool* isOn) : mIsOn(isOn) {}
    bool powerOn() override { return *mIsOn = true; }
    void powerOff() override { *mIsOn = false; }
    bool reset() override { return true; }

  private:
    bool* const mIsOn;
};

class FakeLight : public Light {
  public:
    void turnOn() override { isOn = true; }
    void turnOff() override { isOn = false; }
    std::atomic<bool> isOn = false;
};

// Keeps what Android is told, as text
class Callback : public fingerprint::BnSessionCallback {
  public:
    // Waits for it, and drops all before it
    testing::AssertionResult gets(const std::string& event) {
        std::unique_lock lock(mMutex);
        std::string others;
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (true) {
            while (!mEvents.empty()) {
                const std::string next = mEvents.front();
                mEvents.pop_front();
                if (next == event) return testing::AssertionSuccess();
                others += " " + next;
            }
            if (mChanged.wait_until(lock, deadline) == std::cv_status::timeout) {
                return testing::AssertionFailure() << "no " << event << ", but" << others;
            }
        }
    }

    ScopedAStatus onChallengeGenerated(int64_t challenge) override {
        return add("challenge " + std::to_string(challenge));
    }
    ScopedAStatus onChallengeRevoked(int64_t challenge) override {
        return add("revoked " + std::to_string(challenge));
    }
    ScopedAStatus onAcquired(AcquiredInfo info, int32_t) override {
        return add("acquired " + toString(info));
    }
    ScopedAStatus onError(Error error, int32_t) override { return add(toString(error)); }
    ScopedAStatus onEnrollmentProgress(int32_t id, int32_t remaining) override {
        return add("enrolled " + std::to_string(id) + " " + std::to_string(remaining));
    }
    ScopedAStatus onAuthenticationSucceeded(int32_t, const keymaster::HardwareAuthToken&) override {
        return add("deprecated");
    }
    ScopedAStatus onAuthenticationFailed() override { return add("failed"); }
    ScopedAStatus onLockoutTimed(int64_t durationMillis) override {
        return add(durationMillis > 25000 && durationMillis <= 30000 ? "timed lockout"
                                                                    : "wrong lockout");
    }
    ScopedAStatus onLockoutPermanent() override { return add("permanent lockout"); }
    ScopedAStatus onLockoutCleared() override { return add("lockout cleared"); }
    ScopedAStatus onInteractionDetected() override { return add("interaction"); }
    ScopedAStatus onEnrollmentsEnumerated(const std::vector<int32_t>& ids) override {
        return add("fingers" + join(ids));
    }
    ScopedAStatus onEnrollmentsRemoved(const std::vector<int32_t>& ids) override {
        return add("removed" + join(ids));
    }
    ScopedAStatus onAuthenticatorIdRetrieved(int64_t id) override {
        return add("id " + std::to_string(id));
    }
    ScopedAStatus onAuthenticatorIdInvalidated(int64_t id) override {
        return add("new id " + std::to_string(id));
    }
    ScopedAStatus onSessionClosed() override { return add("closed"); }
    ScopedAStatus onAuthenticationSucceededWithResult(
            const fingerprint::AuthenticateSuccess& success) override {
        const keymaster::HardwareAuthToken& token = success.hat;
        EXPECT_EQ(token.userId, 0x1234);
        EXPECT_EQ(token.timestamp.milliSeconds, 5000);
        EXPECT_EQ(token.authenticatorType, keymaster::HardwareAuthenticatorType::FINGERPRINT);
        EXPECT_EQ(token.mac.size(), 32u);
        return add("succeeded " + std::to_string(success.enrollmentId) + " " +
                   std::to_string(token.challenge));
    }

  private:
    static std::string join(const std::vector<int32_t>& ids) {
        std::string text;
        for (int32_t id : ids) text += " " + std::to_string(id);
        return text;
    }

    ScopedAStatus add(std::string event) {
        std::lock_guard lock(mMutex);
        mEvents.push_back(std::move(event));
        mChanged.notify_all();
        return ScopedAStatus::ok();
    }

    std::mutex mMutex;
    std::condition_variable mChanged;
    std::deque<std::string> mEvents;
};

keymaster::HardwareAuthToken passwordToken() {
    keymaster::HardwareAuthToken token;
    token.challenge = 1;
    token.timestamp.milliSeconds = 1'000'000;
    token.mac.resize(32);
    return token;
}

class FingerprintTest : public testing::Test {
  protected:
    void SetUp() override {
        const auto finger = std::make_shared<Finger>();
        mHardware.reset(new Hardware{
                .finger = finger,
                .light = mLight,
                .tokenTime = [this] { return mTokenTime; },
                .matcher = Matcher({
                        .app = std::make_unique<dualfp::Dualfp>([this] { return mApp.open(); }),
                        .fetchTokenKey = [] { return Matcher::Bytes(50, 1); },
                        .sensor = std::make_unique<FakeSensor>(&mSensorIsOn),
                        .light = mLight,
                        .finger = finger,
                        .batteryTemperature = [] { return 250; },
                        .calibration = {path("calibration"), path("factory")},
                }),
                .worker = {},
        });
        mFingerprint = ndk::SharedRefBase::make<Fingerprint>(
                mHardware, [this](int32_t) { return std::string(mDirectory.path); });
        openSession();
    }

    void TearDown() override {
        mSession->close();
        EXPECT_TRUE(mCallback->gets("closed"));
        EXPECT_FALSE(mLight->isOn);
    }

    std::string path(const std::string& name) { return mDirectory.path + ("/" + name); }

    void openSession() {
        mCallback = ndk::SharedRefBase::make<Callback>();
        ASSERT_TRUE(mFingerprint->createSession(0, 0, mCallback, &mSession).isOk());
    }

    // What SystemUI tells of a touch
    void touch(FakeDualfp::Touch what, const std::string& event) {
        mApp.touches.push_back(what);
        mSession->onPointerDownWithContext({});
        mSession->onUiReady();
        EXPECT_TRUE(mCallback->gets(event));
        mSession->onPointerUpWithContext({});
    }

    void enrollFinger() {
        ASSERT_TRUE(mSession->enroll(passwordToken(), &mCancellation).isOk());
        mApp.progressPerTouch = 100;
        const int32_t number = static_cast<int32_t>(mStorage.freeFinger().value());
        touch({}, "enrolled " + std::to_string(number) + " 0");
    }

    TemporaryDir mDirectory;
    UserStorage mStorage{mDirectory.path};
    FakeDualfp mApp;
    bool mSensorIsOn = false;
    std::optional<int64_t> mTokenTime = 1'000'500;
    const std::shared_ptr<FakeLight> mLight = std::make_shared<FakeLight>();
    std::shared_ptr<Hardware> mHardware;
    std::shared_ptr<Fingerprint> mFingerprint;
    std::shared_ptr<Callback> mCallback;
    std::shared_ptr<fingerprint::ISession> mSession;
    std::shared_ptr<common::ICancellationSignal> mCancellation;
};

TEST_F(FingerprintTest, EnrollsWithSeveralTouches) {
    mSession->generateChallenge();
    EXPECT_TRUE(mCallback->gets("challenge 1"));
    mSession->getAuthenticatorId();
    EXPECT_TRUE(mCallback->gets("id 0"));

    ASSERT_TRUE(mSession->enroll(passwordToken(), &mCancellation).isOk());
    touch({}, "enrolled 1 50");
    touch({.badImage = dualfp::kImageDirty}, "acquired SENSOR_DIRTY");
    EXPECT_TRUE(mStorage.fingers().empty());
    touch({}, "enrolled 1 0");
    EXPECT_TRUE(mApp.wasLit);

    mSession->enumerateEnrollments();
    EXPECT_TRUE(mCallback->gets("fingers 1"));
    mSession->getAuthenticatorId();
    EXPECT_TRUE(mCallback->gets("id " + std::to_string(0xa001)));
    EXPECT_FALSE(mSensorIsOn);
    EXPECT_EQ(mStorage.templates(), FakeDualfp::sized(1000, 1));
    mSession->revokeChallenge(1);
    EXPECT_TRUE(mCallback->gets("revoked 1"));
}

TEST_F(FingerprintTest, RefusesToEnrollWithoutPassword) {
    mApp.acceptsTokens = false;
    ASSERT_TRUE(mSession->enroll(passwordToken(), &mCancellation).isOk());
    EXPECT_TRUE(mCallback->gets("UNABLE_TO_PROCESS"));
    ASSERT_TRUE(mSession->enroll({}, &mCancellation).isOk());
    EXPECT_TRUE(mCallback->gets("UNABLE_TO_PROCESS"));
}

TEST_F(FingerprintTest, HasRoomForFourFingers) {
    for (int i = 0; i < 4; i++) enrollFinger();
    ASSERT_TRUE(mSession->enroll(passwordToken(), &mCancellation).isOk());
    EXPECT_TRUE(mCallback->gets("NO_SPACE"));

    mSession->removeEnrollments({2});
    EXPECT_TRUE(mCallback->gets("removed 2"));
    mSession->getAuthenticatorId();
    EXPECT_TRUE(mCallback->gets("id " + std::to_string(0xa004)));
    enrollFinger();
    EXPECT_EQ(mApp.enrolledFinger, 2u);

    mSession->removeEnrollments({1, 2, 3, 4});
    EXPECT_TRUE(mCallback->gets("removed 1 2 3 4"));
    mSession->getAuthenticatorId();
    EXPECT_TRUE(mCallback->gets("id 0"));
    EXPECT_TRUE(mStorage.secureId().empty());
}

TEST_F(FingerprintTest, AuthenticatesAFinger) {
    enrollFinger();
    ASSERT_TRUE(mSession->authenticate(77, &mCancellation).isOk());
    touch({.badImage = dualfp::kImagePartial}, "acquired PARTIAL");
    touch({}, "failed");
    touch({.finger = 1, .updatesTemplate = true}, "succeeded 1 77");
    mSession->enumerateEnrollments();
    EXPECT_TRUE(mCallback->gets("fingers 1"));
    EXPECT_EQ(mStorage.templates(), FakeDualfp::sized(700, 0xee));
    EXPECT_EQ(mStorage.failures(), 0u);
    EXPECT_FALSE(mSensorIsOn);
}

TEST_F(FingerprintTest, SendsLargeTemplatesInPieces) {
    mApp.templateSize = dualfp::kTemplatePiece - 10;
    enrollFinger();
    enrollFinger();
    ASSERT_TRUE(mSession->authenticate(1, &mCancellation).isOk());
    touch({.finger = 2}, "succeeded 2 1");
    EXPECT_EQ(mApp.templatesReceived, 2 * mApp.templateSize);
}

TEST_F(FingerprintTest, LocksOutAfterFiveFailures) {
    enrollFinger();
    ASSERT_TRUE(mSession->authenticate(1, &mCancellation).isOk());
    for (int i = 0; i < 5; i++) touch({}, "failed");
    EXPECT_TRUE(mCallback->gets("timed lockout"));
    ASSERT_TRUE(mSession->authenticate(1, &mCancellation).isOk());
    EXPECT_TRUE(mCallback->gets("timed lockout"));

    // A restart doesn't end it
    mSession->close();
    EXPECT_TRUE(mCallback->gets("closed"));
    openSession();
    ASSERT_TRUE(mSession->authenticate(1, &mCancellation).isOk());
    EXPECT_TRUE(mCallback->gets("timed lockout"));

    // An old token doesn't, or one that isn't signed. The password does.
    mTokenTime = 1'000'000 + 10 * 60 * 1000;
    mSession->resetLockout(passwordToken());
    EXPECT_TRUE(mCallback->gets("UNABLE_TO_PROCESS"));
    mTokenTime = 1'000'500;
    mApp.acceptsTokens = false;
    mSession->resetLockout(passwordToken());
    EXPECT_TRUE(mCallback->gets("UNABLE_TO_PROCESS"));
    mApp.acceptsTokens = true;
    mSession->resetLockout(passwordToken());
    EXPECT_TRUE(mCallback->gets("lockout cleared"));
    ASSERT_TRUE(mSession->authenticate(1, &mCancellation).isOk());
    touch({.finger = 1}, "succeeded 1 1");
}

TEST_F(FingerprintTest, CancelsWhileItWaits) {
    enrollFinger();
    ASSERT_TRUE(mSession->authenticate(1, &mCancellation).isOk());
    std::shared_ptr<common::ICancellationSignal> unused;
    EXPECT_FALSE(mSession->authenticate(2, &unused).isOk()) << "one at a time";
    mCancellation->cancel();
    EXPECT_TRUE(mCallback->gets("CANCELED"));
    EXPECT_EQ(mApp.cancelled, std::vector<uint32_t>{dualfp::kCancelIdentify});

    // The old signal has no effect on the next operation
    const auto old = mCancellation;
    ASSERT_TRUE(mSession->authenticate(3, &mCancellation).isOk());
    old->cancel();
    touch({.finger = 1}, "succeeded 1 3");
}

TEST_F(FingerprintTest, DetectsAnyFinger) {
    mSession->detectInteraction(&mCancellation);
    EXPECT_TRUE(mCallback->gets("UNABLE_TO_PROCESS"));
    enrollFinger();
    mSession->detectInteraction(&mCancellation);
    touch({}, "interaction");
    EXPECT_EQ(mStorage.failures(), 0u);
    mSession->detectInteraction(&mCancellation);
    touch({.finger = 1}, "interaction");
}

TEST_F(FingerprintTest, StartsAgainAfterTheApplication) {
    enrollFinger();
    EXPECT_EQ(mApp.preparedTimes, 1u);
    EXPECT_EQ(mApp.tokenKeysSet, 1u);
    mApp.isLoaded = false;
    ASSERT_TRUE(mSession->authenticate(1, &mCancellation).isOk());
    EXPECT_TRUE(mCallback->gets("HW_UNAVAILABLE"));
    mApp.isLoaded = true;
    mApp.restoresTokenKey = false;
    ASSERT_TRUE(mSession->authenticate(1, &mCancellation).isOk());
    touch({.finger = 1}, "succeeded 1 1");
    EXPECT_EQ(mApp.preparedTimes, 2u);
    EXPECT_EQ(mApp.tokenKeysSet, 2u);
}

TEST_F(FingerprintTest, FallsBackToTheFactorysCalibration) {
    const std::string factory(500, 'f');
    ASSERT_TRUE(WriteStringToFile(factory, path("factory")));
    ASSERT_TRUE(WriteStringToFile("lost", path("calibration")));
    mApp.acceptedCalibration.assign(factory.begin(), factory.end());
    mSession->generateChallenge();
    EXPECT_TRUE(mCallback->gets("challenge 1"));
    EXPECT_EQ(readFile(path("calibration")), FakeDualfp::sized(300, 0xca));
    std::string kept;
    EXPECT_TRUE(ReadFileToString(path("factory"), &kept));
    EXPECT_EQ(kept, factory);
}

TEST_F(FingerprintTest, ClosesAForgottenSession) {
    enrollFinger();
    ASSERT_TRUE(mSession->authenticate(1, &mCancellation).isOk());
    const auto forgotten = mCallback;
    openSession();
    EXPECT_TRUE(forgotten->gets("closed"));
    ASSERT_TRUE(mSession->authenticate(5, &mCancellation).isOk());
    touch({.finger = 1}, "succeeded 1 5");
}

TEST(LockoutTest, PausesAndThenWantsThePassword) {
    static Lockout::Clock::time_point now;
    now = Lockout::Clock::now();
    const auto clock = [] { return now; };
    TemporaryDir directory;
    const UserStorage storage(directory.path);
    Lockout lockout(storage, clock);
    for (int i = 1; i <= 19; i++) {
        lockout.addFailure();
        EXPECT_EQ(lockout.state(), i % 5 == 0 ? Lockout::State::kTimed : Lockout::State::kNone);
        now += 30s;
        EXPECT_EQ(lockout.state(), Lockout::State::kNone);
    }
    lockout.addFailure();
    now += 1h;
    EXPECT_EQ(lockout.state(), Lockout::State::kPermanent);
    EXPECT_EQ(Lockout(storage, clock).state(), Lockout::State::kPermanent);
    lockout.clear();
    EXPECT_EQ(Lockout(storage, clock).state(), Lockout::State::kNone);

    ASSERT_TRUE(WriteStringToFile("?", directory.path + std::string("/failures")));
    EXPECT_EQ(Lockout(storage, clock).state(), Lockout::State::kPermanent);
}

TEST(LightTest, RestoresTheBrightness) {
    TemporaryDir directory;
    const std::string path = directory.path + std::string("/brightness");
    ASSERT_TRUE(WriteStringToFile("120\n", path));
    ASSERT_TRUE(WriteStringToFile("365\n", directory.path + std::string("/max_brightness")));
    BacklightLight light(directory.path);
    std::string brightness;
    light.turnOff();
    light.turnOn();
    ASSERT_TRUE(ReadFileToString(path, &brightness));
    EXPECT_EQ(brightness, "365");
    light.turnOff();
    ASSERT_TRUE(ReadFileToString(path, &brightness));
    EXPECT_EQ(brightness, "120");

    // Android's own change stays
    light.turnOn();
    ASSERT_TRUE(WriteStringToFile("80", path));
    light.turnOff();
    ASSERT_TRUE(ReadFileToString(path, &brightness));
    EXPECT_EQ(brightness, "80");
}

// Answers with what the test gives it
class ScriptedApp : public TrustedApp {
  public:
    using Answer = std::function<void(std::span<uint8_t> command, std::span<uint8_t> response)>;
    explicit ScriptedApp(Answer answer) : mAnswer(std::move(answer)) {}

    std::span<uint8_t> command(size_t size) override {
        mCommand.assign(size, 0);
        return mCommand;
    }
    std::span<uint8_t> response(size_t size) override {
        mResponse.assign(size, 0);
        return mResponse;
    }
    std::span<const uint8_t> send(size_t size) override {
        mAnswer(mCommand, response(size));
        return mResponse;
    }
    std::span<const uint8_t> sendForAnswerOverCommand(size_t size) override {
        send(size);
        return mCommand;
    }
    void clear() override {}

  private:
    const Answer mAnswer;
    std::vector<uint8_t> mCommand;
    std::vector<uint8_t> mResponse;
};

uint32_t word(std::span<const uint8_t> memory, size_t offset) {
    uint32_t value;
    memcpy(&value, memory.data() + offset, sizeof(value));
    return value;
}

void setWord(std::span<uint8_t> memory, size_t offset, uint32_t value) {
    memcpy(memory.data() + offset, &value, sizeof(value));
}

TEST(TokenKeyTest, GoesThroughBothApplications) {
    const TokenKey tokenKey(
            [] {
                return std::make_unique<ScriptedApp>([](auto command, auto) {
                    EXPECT_EQ(command.size(), 0x14080u);
                    EXPECT_EQ(word(command, 0), 0x203u);
                    EXPECT_EQ(word(command, 4), 8u);
                    EXPECT_EQ(word(command, 8), 0xa000u);
                    EXPECT_STREQ(reinterpret_cast<char*>(&command[0x10]), "authhat");
                    setWord(command, 8, 120);
                    command[0xa010] = 0x11;
                });
            },
            [] {
                return std::make_unique<ScriptedApp>([](auto command, auto response) {
                    if (word(command, 0) == 1) {
                        EXPECT_EQ(command[4], 0x11);
                        EXPECT_EQ(word(command, 0x3ec), 120u);
                    } else {
                        EXPECT_EQ(word(command, 0), 2u);
                        EXPECT_EQ(word(command, 4), 2u);
                        response[0] = 0x22;
                        setWord(response, 0x3e8, 90);
                    }
                });
            });
    std::vector<uint8_t> expected(90);
    expected[0] = 0x22;
    EXPECT_EQ(tokenKey.fetch(), expected);
}

TEST(TokenKeyTest, NeedsBothApplications) {
    const auto none = [] { return std::unique_ptr<TrustedApp>(); };
    EXPECT_EQ(TokenKey(none, none).fetch(), std::nullopt);
    const auto refuses = [] {
        return std::make_unique<ScriptedApp>(
                [](auto command, auto) { setWord(command, 0xc, 0xffffffff); });
    };
    EXPECT_EQ(TokenKey(refuses, refuses).fetch(), std::nullopt);
}

}  // namespace
}  // namespace gts6lwifi
