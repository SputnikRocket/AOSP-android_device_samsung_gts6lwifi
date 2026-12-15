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

#include "BatteryAge.h"
#include "CapacityEstimator.h"

#include <cstdint>
#include <string>

#include <android-base/file.h>
#include <gtest/gtest.h>

namespace aidl::android::hardware::health::gts6lwifi {
namespace {

using ::android::base::ReadFileToString;
using ::android::base::WriteStringToFile;

constexpr int kDesignUah = 7040000;
constexpr int64_t kMinuteNs = 60'000'000'000;

std::string Read(const std::string& path) {
    std::string content;
    ReadFileToString(path, &content);
    return content;
}

TEST(AgeCompensationTest, StepsByCycles) {
    EXPECT_EQ(AgeCompensation::stepFor(0), 0u);
    EXPECT_EQ(AgeCompensation::stepFor(299), 0u);
    EXPECT_EQ(AgeCompensation::stepFor(300), 1u);
    EXPECT_EQ(AgeCompensation::stepFor(699), 2u);
    EXPECT_EQ(AgeCompensation::stepFor(700), 3u);
    EXPECT_EQ(AgeCompensation::stepFor(5000), 4u);
}

TEST(AgeCompensationTest, WritesTheFloatVoltageOnce) {
    TemporaryDir dir;
    const std::string path = std::string(dir.path) + "/constant_charge_voltage";
    AgeCompensation age(path);

    EXPECT_EQ(age.update(10), 0u);
    EXPECT_EQ(Read(path), "4350000");

    // Not written again while the step stays
    ASSERT_TRUE(WriteStringToFile("x", path));
    EXPECT_EQ(age.update(20), 0u);
    EXPECT_EQ(Read(path), "x");

    EXPECT_EQ(age.update(1200), 4u);
    EXPECT_EQ(Read(path), "4240000");
}

TEST(AgeCompensationTest, ScalesTheLevelToTheSmallerFullCharge) {
    for (int level = 0; level <= 100; level++) {
        EXPECT_EQ(AgeCompensation::scaleLevel(level, 0), level);
    }
    // At the last step, the gauge reads about 92 % at the lower full charge
    EXPECT_EQ(AgeCompensation::scaleLevel(92, 4), 100);
    EXPECT_EQ(AgeCompensation::scaleLevel(100, 4), 100);
    EXPECT_EQ(AgeCompensation::scaleLevel(46, 4), 50);
    EXPECT_EQ(AgeCompensation::scaleLevel(0, 4), 0);
}

TEST(StockCyclesTest, ReadsTheDischargedPercents) {
    TemporaryDir dir;
    const std::string path = std::string(dir.path) + "/batt_discharge_level";
    EXPECT_EQ(ReadStockCycles(path), 0);
    ASSERT_TRUE(WriteStringToFile("45678\n", path));
    EXPECT_EQ(ReadStockCycles(path), 456);
    ASSERT_TRUE(WriteStringToFile("garbage", path));
    EXPECT_EQ(ReadStockCycles(path), 0);
}

class CapacityEstimatorTest : public ::testing::Test {
  protected:
    std::string path() const { return std::string(dir_.path) + "/capacity"; }

    // Charges from |from| to |to| percent at |ua|, with a sample a minute,
    // for a battery of |fullUah|; then stops charging
    static void charge(CapacityEstimator& estimator, int from, int to, int ua, int fullUah,
                       int64_t* now) {
        const double percentPerMinute = ua / 60.0 / fullUah * 100;
        double level = from;
        while (level < to) {
            estimator.update(static_cast<int>(level), ua, true, kDesignUah, *now);
            level += percentPerMinute;
            *now += kMinuteNs;
        }
        estimator.update(to, ua, true, kDesignUah, *now);
        *now += kMinuteNs;
        estimator.update(to, 0, false, kDesignUah, *now);
    }

    TemporaryDir dir_;
};

TEST_F(CapacityEstimatorTest, MeasuresAChargeAndKeepsIt) {
    int64_t now = kMinuteNs;
    {
        CapacityEstimator estimator(path());
        EXPECT_EQ(estimator.fullChargeUah(), 0);
        charge(estimator, 20, 90, 2000000, 6000000, &now);
        EXPECT_NEAR(estimator.fullChargeUah(), 6000000, 6000000 / 50);
        EXPECT_NEAR(estimator.stateOfHealth(kDesignUah), 85, 2);
    }
    CapacityEstimator estimator(path());
    EXPECT_NEAR(estimator.fullChargeUah(), 6000000, 6000000 / 50);
}

TEST_F(CapacityEstimatorTest, MovesAQuarterOfTheWay) {
    int64_t now = kMinuteNs;
    CapacityEstimator estimator(path());
    charge(estimator, 20, 90, 2000000, 6000000, &now);
    const int first = estimator.fullChargeUah();
    charge(estimator, 20, 90, 2000000, 5000000, &now);
    EXPECT_NEAR(estimator.fullChargeUah(), (first * 3 + 5000000) / 4, 5000000 / 50);
}

TEST_F(CapacityEstimatorTest, IgnoresShortCharges) {
    int64_t now = kMinuteNs;
    CapacityEstimator estimator(path());
    charge(estimator, 50, 80, 2000000, 6000000, &now);
    EXPECT_EQ(estimator.fullChargeUah(), 0);
}

TEST_F(CapacityEstimatorTest, DropsAChargeWithAGap) {
    int64_t now = kMinuteNs;
    CapacityEstimator estimator(path());
    estimator.update(20, 2000000, true, kDesignUah, now);
    // Samples stop for an hour: the count restarts from 60 %
    now += 60 * kMinuteNs;
    charge(estimator, 60, 90, 2000000, 6000000, &now);
    EXPECT_EQ(estimator.fullChargeUah(), 0);
}

TEST_F(CapacityEstimatorTest, DropsImplausibleMeasurements) {
    int64_t now = kMinuteNs;
    CapacityEstimator estimator(path());
    charge(estimator, 20, 90, 2000000, 2000000, &now);
    EXPECT_EQ(estimator.fullChargeUah(), 0);
}

TEST_F(CapacityEstimatorTest, NoEstimateWithoutTheDirectory) {
    int64_t now = kMinuteNs;
    CapacityEstimator estimator(std::string(dir_.path) + "/missing/capacity");
    charge(estimator, 20, 90, 2000000, 6000000, &now);
    EXPECT_NEAR(estimator.fullChargeUah(), 6000000, 6000000 / 50);
    EXPECT_EQ(Read(std::string(dir_.path) + "/missing/capacity"), "");
}

}  // namespace
}  // namespace aidl::android::hardware::health::gts6lwifi
