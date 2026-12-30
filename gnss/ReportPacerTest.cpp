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

#include "ReportPacer.h"

#include <vector>

#include <gtest/gtest.h>

namespace gts6lwifi::gnss {
namespace {

// Which of the reports at these times are due
std::vector<int> Due(uint32_t interval_ms, const std::vector<int>& times_ms) {
    ReportPacer pacer;
    pacer.SetInterval(interval_ms);
    std::vector<int> due;
    for (const int time_ms : times_ms) {
        if (pacer.IsDue(time_ms * int64_t{1'000'000})) due.push_back(time_ms);
    }
    return due;
}

TEST(ReportPacerTest, KeepsLongIntervals) {
    EXPECT_EQ(Due(2000, {1000, 2001, 2999, 4002, 5000, 6001}), (std::vector{1000, 2999, 5000}));
    EXPECT_EQ(Due(4000, {1000, 2000, 3000, 4000, 4990, 6000, 9000}),
              (std::vector{1000, 4990, 9000}));
}

TEST(ReportPacerTest, TakesAllAtShortIntervals) {
    const std::vector<int> early = {1000, 1900, 2100, 2200};
    EXPECT_EQ(Due(1000, early), early);
    EXPECT_EQ(Due(100, early), early);
}

TEST(ReportPacerTest, StartsAnew) {
    ReportPacer pacer;
    pacer.SetInterval(20000);
    EXPECT_TRUE(pacer.IsDue(1'000'000'000));
    EXPECT_FALSE(pacer.IsDue(2'000'000'000));
    pacer.SetInterval(2000);
    EXPECT_TRUE(pacer.IsDue(3'000'000'000));
}

}  // namespace
}  // namespace gts6lwifi::gnss
