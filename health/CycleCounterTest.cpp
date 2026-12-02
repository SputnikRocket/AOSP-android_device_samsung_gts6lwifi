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

#include "CycleCounter.h"

#include <sys/stat.h>

#include <string>

#include <android-base/file.h>
#include <gtest/gtest.h>

namespace aidl::android::hardware::health::gts6lwifi {
namespace {

using ::android::base::ReadFileToString;
using ::android::base::WriteStringToFile;

class CycleCounterTest : public ::testing::Test {
  protected:
    std::string path() const { return std::string(dir_.path) + "/cycles"; }

    // Takes the levels from |from| to |to|, one percent at a time
    static int sweep(CycleCounter& counter, int from, int to, bool charging) {
        int cycles = 0;
        for (int level = from;; level += from < to ? 1 : -1) {
            cycles = counter.update(level, charging);
            if (level == to) break;
        }
        return cycles;
    }

    TemporaryDir dir_;  // android-base/file.h's
};

TEST_F(CycleCounterTest, CountsWhatIsCharged) {
    CycleCounter counter(path());
    EXPECT_EQ(sweep(counter, 20, 100, true), 0);   // 80 percent
    EXPECT_EQ(sweep(counter, 100, 20, false), 0);  // discharging isn't counted
    EXPECT_EQ(sweep(counter, 20, 39, true), 0);    // 99
    EXPECT_EQ(counter.update(40, true), 1);        // 100: one cycle
    EXPECT_EQ(sweep(counter, 40, 100, true), 1);   // 160
}

TEST_F(CycleCounterTest, KeepsTheCountAcrossRestarts) {
    {
        CycleCounter counter(path());
        sweep(counter, 1, 100, true);
        sweep(counter, 100, 50, false);
        EXPECT_EQ(sweep(counter, 50, 100, true), 1);  // 149
        EXPECT_EQ(counter.update(90, false), 1);
    }

    std::string content;
    ASSERT_TRUE(ReadFileToString(path(), &content));
    EXPECT_EQ(content, "149 90\n");

    // Charged to 100 while Android wasn't running: counted, whatever the
    // charging state now
    CycleCounter counter(path());
    EXPECT_EQ(counter.update(100, false), 1);  // 159
    sweep(counter, 100, 59, false);
    EXPECT_EQ(sweep(counter, 59, 100, true), 2);  // 200
}

TEST_F(CycleCounterTest, IgnoresRoundingWhileDischarging) {
    CycleCounter counter(path());
    for (int i = 0; i < 200; i++) counter.update(51 - i % 2, false);  // ends at 50
    EXPECT_EQ(sweep(counter, 50, 100, true), 0);                       // 50
    EXPECT_EQ(counter.update(1, false), 0);
    EXPECT_EQ(sweep(counter, 1, 51, true), 1);  // 100
}

TEST_F(CycleCounterTest, IgnoresRoundingWhileCharging) {
    CycleCounter counter(path());
    counter.update(50, true);
    for (int i = 0; i < 200; i++) counter.update(51 - i % 2, true);
    std::string content;
    ASSERT_TRUE(ReadFileToString(path(), &content));
    EXPECT_EQ(content, "1 51\n");
}

TEST_F(CycleCounterTest, IgnoresUnknownLevels) {
    CycleCounter counter(path());
    counter.update(80, false);
    counter.update(0, false);  // no reading
    EXPECT_EQ(sweep(counter, 80, 100, true), 0);
    std::string content;
    ASSERT_TRUE(ReadFileToString(path(), &content));
    EXPECT_EQ(content, "20 100\n");
}

TEST_F(CycleCounterTest, WaitsForTheDirectory) {
    const std::string dir = std::string(dir_.path) + "/health";
    CycleCounter counter(dir + "/cycles");
    EXPECT_EQ(sweep(counter, 1, 100, true), 0);

    ASSERT_EQ(mkdir(dir.c_str(), 0700), 0);
    EXPECT_EQ(counter.update(1, false), 0);
    EXPECT_EQ(sweep(counter, 1, 100, true), 0);  // 99
    sweep(counter, 100, 99, false);
    EXPECT_EQ(counter.update(100, true), 1);
}

TEST_F(CycleCounterTest, StartsOverFromAnInvalidFile) {
    ASSERT_TRUE(WriteStringToFile("garbage\n", path()));
    CycleCounter counter(path());
    counter.update(10, false);
    EXPECT_EQ(sweep(counter, 10, 100, true), 0);
    std::string content;
    ASSERT_TRUE(ReadFileToString(path(), &content));
    EXPECT_EQ(content, "90 100\n");
}

}  // namespace
}  // namespace aidl::android::hardware::health::gts6lwifi
