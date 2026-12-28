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

#include "PowerEntities.h"

#include <filesystem>
#include <fstream>
#include <set>

#include <android-base/file.h>
#include <gtest/gtest.h>

namespace gts6lwifi::powerstats {
namespace {

class PowerEntitiesTest : public testing::Test {
  protected:
    void write(const std::string& path, const std::string& content) {
        const std::filesystem::path file = std::string(mSysfs.path) + path;
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file) << content;
    }

    void addStats(const std::string& name, const std::string& count, const std::string& timeUs,
                  const std::string& lastEntryUs) {
        const std::string path = "/devices/platform/soc@0/c3f0000.sram/" + name;
        write(path + "/count", count);
        write(path + "/time_us", timeUs);
        write(path + "/last_entry_us", lastEntryUs);
    }

    std::vector<Entity> find() { return findEntities(mSysfs.path); }

    TemporaryDir mSysfs;
};

TEST_F(PowerEntitiesTest, nothingThere) {
    EXPECT_TRUE(find().empty());
}

TEST_F(PowerEntitiesTest, sleepStatesOfOneEntityAreTogether) {
    addStats("aosd", "3\n", "2500000\n", "7000999\n");
    addStats("cxsd", "4\n", "3500000\n", "7000000\n");
    addStats("ddr", "5\n", "4500000\n", "6000000\n");
    addStats("slpi", "6212\n", "149408539\n", "0\n");
    addStats("slpi_island", "3115\n", "140593336\n", "0\n");

    const auto entities = find();
    ASSERT_EQ(entities.size(), 2u);
    EXPECT_EQ(entities[0].name, "SoC");
    ASSERT_EQ(entities[0].states.size(), 3u);
    EXPECT_EQ(entities[0].states[2].name, "AOSD");
    EXPECT_EQ(entities[1].name, "Sensor DSP");
    EXPECT_EQ(entities[1].states.size(), 2u);

    const Residency aosd = readResidency(entities[0].states[2]);
    EXPECT_EQ(aosd.timeMs, 2500);
    EXPECT_EQ(aosd.entryCount, 3);
    EXPECT_EQ(aosd.lastEntryMs, 7000);
}

TEST_F(PowerEntitiesTest, cpuIdleStates) {
    for (const std::string cpu : {"cpu0", "cpu7"}) {
        const std::string path = "/devices/system/cpu/" + cpu + "/cpuidle/state";
        write(path + "0/name", "WFI\n");
        write(path + "0/time", "1000\n");
        write(path + "0/usage", "10\n");
        write(path + "1/name", "cpu-sleep-0\n");
        write(path + "1/time", "123456789\n");
        write(path + "1/usage", "20\n");
    }

    const auto entities = find();
    ASSERT_EQ(entities.size(), 2u);
    EXPECT_EQ(entities[1].name, "CPU7");
    ASSERT_EQ(entities[1].states.size(), 2u);
    EXPECT_EQ(entities[1].states[0].name, "WFI");

    const Residency sleep = readResidency(entities[1].states[1]);
    EXPECT_EQ(sleep.timeMs, 123456);
    EXPECT_EQ(sleep.entryCount, 20);
    EXPECT_EQ(sleep.lastEntryMs, 0);
}

TEST_F(PowerEntitiesTest, devicesInMilliseconds) {
    const std::string power = "/devices/platform/soc@0/2c00000.gpu/power/";
    write(power + "runtime_active_time", "1234\n");
    write(power + "runtime_suspended_time", "5678\n");

    const auto entities = find();
    ASSERT_EQ(entities.size(), 1u);
    EXPECT_EQ(entities[0].name, "GPU");
    ASSERT_EQ(entities[0].states.size(), 2u);
    EXPECT_EQ(readResidency(entities[0].states[0]).timeMs, 1234);
    EXPECT_EQ(readResidency(entities[0].states[1]).timeMs, 5678);
}

// A remote processor that hasn't started: the files are there, but reading
// them fails
TEST_F(PowerEntitiesTest, unreadableIsZero) {
    addStats("adsp", "", "", "");

    const auto entities = find();
    ASSERT_EQ(entities.size(), 1u);
    const Residency sleep = readResidency(entities[0].states[0]);
    EXPECT_EQ(sleep.timeMs, 0);
    EXPECT_EQ(sleep.entryCount, 0);
    EXPECT_EQ(sleep.lastEntryMs, 0);
}

}  // namespace
}  // namespace gts6lwifi::powerstats
