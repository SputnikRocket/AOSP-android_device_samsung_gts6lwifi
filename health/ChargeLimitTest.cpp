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

#include "ChargeLimit.h"

#include <string>

#include <android-base/file.h>
#include <gtest/gtest.h>

namespace aidl::android::hardware::health::gts6lwifi {
namespace {

using ::android::base::ReadFileToString;
using ::android::base::WriteStringToFile;

class ChargeLimitTest : public ::testing::Test {
  protected:
    std::string behaviourPath() const { return std::string(dir_.path) + "/charge_behaviour"; }
    std::string settingPath() const { return std::string(dir_.path) + "/charge_limit"; }

    std::string behaviour() const {
        std::string content;
        ReadFileToString(behaviourPath(), &content);
        return content;
    }

    TemporaryDir dir_;  // android-base/file.h's
};

TEST_F(ChargeLimitTest, OffByDefault) {
    ChargeLimit limit(behaviourPath(), settingPath());
    EXPECT_FALSE(limit.enabled());
    EXPECT_FALSE(limit.update(100, true));
    EXPECT_EQ(behaviour(), "auto");
}

TEST_F(ChargeLimitTest, StopsAtTheLimitAndResumesBelowIt) {
    ChargeLimit limit(behaviourPath(), settingPath());
    ASSERT_TRUE(limit.setEnabled(true));

    for (int level = 50; level < ChargeLimit::kStopLevel; level++) {
        EXPECT_FALSE(limit.update(level, true)) << level;
    }
    EXPECT_TRUE(limit.update(ChargeLimit::kStopLevel, true));
    EXPECT_EQ(behaviour(), "inhibit-charge");

    // Held off on the way down, until below the resume level
    for (int level = ChargeLimit::kStopLevel; level >= ChargeLimit::kResumeLevel; level--) {
        EXPECT_TRUE(limit.update(level, true)) << level;
    }
    EXPECT_FALSE(limit.update(ChargeLimit::kResumeLevel - 1, true));
    EXPECT_EQ(behaviour(), "auto");
}

TEST_F(ChargeLimitTest, PluggedInAgainChargesUpToTheLimit) {
    ChargeLimit limit(behaviourPath(), settingPath());
    ASSERT_TRUE(limit.setEnabled(true));
    EXPECT_TRUE(limit.update(86, true));

    EXPECT_FALSE(limit.update(84, false));
    EXPECT_EQ(behaviour(), "auto");
    EXPECT_FALSE(limit.update(84, true));
    EXPECT_TRUE(limit.update(85, true));
}

TEST_F(ChargeLimitTest, TellsWhetherItHolds) {
    ChargeLimit limit(behaviourPath(), settingPath());
    ASSERT_TRUE(limit.setEnabled(true));
    EXPECT_FALSE(limit.held());
    limit.update(85, true);
    EXPECT_TRUE(limit.held());
    limit.update(80, true);
    EXPECT_TRUE(limit.held());
    limit.update(79, true);
    EXPECT_FALSE(limit.held());
}

TEST_F(ChargeLimitTest, TurnedOffLetsTheChargingGo) {
    ChargeLimit limit(behaviourPath(), settingPath());
    ASSERT_TRUE(limit.setEnabled(true));
    EXPECT_TRUE(limit.update(90, true));

    ASSERT_TRUE(limit.setEnabled(false));
    EXPECT_FALSE(limit.update(90, true));
    EXPECT_EQ(behaviour(), "auto");
}

TEST_F(ChargeLimitTest, UnknownLevelDoesNotHold) {
    ChargeLimit limit(behaviourPath(), settingPath());
    ASSERT_TRUE(limit.setEnabled(true));
    EXPECT_FALSE(limit.update(0, true));
}

TEST_F(ChargeLimitTest, KeepsTheSetting) {
    {
        ChargeLimit limit(behaviourPath(), settingPath());
        ASSERT_TRUE(limit.setEnabled(true));
    }
    ChargeLimit limit(behaviourPath(), settingPath());
    EXPECT_TRUE(limit.enabled());
    EXPECT_TRUE(limit.update(90, true));
}

TEST_F(ChargeLimitTest, NoLimitWithoutTheDirectory) {
    ChargeLimit limit(behaviourPath(), std::string(dir_.path) + "/missing/charge_limit");
    EXPECT_FALSE(limit.setEnabled(true));
    EXPECT_FALSE(limit.update(90, true));
}

TEST_F(ChargeLimitTest, WritesOnlyChanges) {
    ChargeLimit limit(behaviourPath(), settingPath());
    ASSERT_TRUE(limit.setEnabled(true));
    EXPECT_TRUE(limit.update(90, true));

    // Something else rewrote it: the limit doesn't fight it on every update
    ASSERT_TRUE(WriteStringToFile("auto", behaviourPath()));
    EXPECT_TRUE(limit.update(90, true));
    EXPECT_EQ(behaviour(), "auto");
}

}  // namespace
}  // namespace aidl::android::hardware::health::gts6lwifi
