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

#include "ChargeTime.h"

#include <gtest/gtest.h>

namespace aidl::android::hardware::health::gts6lwifi {
namespace {

TEST(ChargeTimeTest, ChargesAtTheCurrentThenByTheTable) {
    // 86 % of 6050 mAh at 3011 mA, then the table's 1740 s
    EXPECT_EQ(ChargeTimeSeconds(0, 1000, 3011), 6050 * 860 * 36 / 10 / 3011 + 1740);
    EXPECT_EQ(ChargeTimeSeconds(900, 1000, 3011), 1427);
    // Halfway between 90 % and 91 %
    EXPECT_EQ(ChargeTimeSeconds(905, 1000, 3011), 1332 + (1427 - 1332) / 2);
}

TEST(ChargeTimeTest, SmallCurrentsChargeToTheEnd) {
    EXPECT_EQ(ChargeTimeSeconds(500, 1000, 475), 6050 * 500 * 36 / 10 / 475);
}

TEST(ChargeTimeTest, FallsWithTheLevel) {
    for (const int ma : {475, 1000, 1500, 2100, 3000, 3250}) {
        for (int level = 1; level <= 1000; level++) {
            EXPECT_LE(ChargeTimeSeconds(level, 1000, ma), ChargeTimeSeconds(level - 1, 1000, ma))
                    << "at " << level << ", " << ma << " mA";
        }
    }
}

TEST(ChargeTimeTest, StopsAtTheLimit) {
    EXPECT_EQ(ChargeTimeSeconds(850, 850, 2000), 0);
    EXPECT_EQ(ChargeTimeSeconds(900, 850, 2000), 0);
    EXPECT_NEAR(ChargeTimeSeconds(750, 850, 2000), 6050 * 100 * 36 / 10 / 2000, 1);
}

TEST(ChargeTimeTest, UnknownWithoutACharge) {
    EXPECT_EQ(ChargeTimeSeconds(500, 1000, 0), -1);
    EXPECT_EQ(ChargeTimeSeconds(500, 1000, -800), -1);
    EXPECT_EQ(ChargeTimeSeconds(-1, 1000, 2000), -1);
}

}  // namespace
}  // namespace aidl::android::hardware::health::gts6lwifi
