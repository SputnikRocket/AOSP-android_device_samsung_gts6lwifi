/*
 * Copyright 2026 The Android Open Source Project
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

#include <android-base/file.h>
#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <initializer_list>

#include "aidl/CpuHeadroom.h"

namespace aidl::google::hardware::power::impl::pixel {

class CpuHeadroomTest : public ::testing::Test {
  protected:
    // A small CPU and a big one, with a clock each
    void SetUp() override {
        for (const std::string cpu : {"0", "1"}) {
            const std::string policy = "devices/system/cpu/cpufreq/policy" + cpu;
            write(policy + "/related_cpus", cpu + "\n");
            write(policy + "/cpuinfo_max_freq", "2000000\n");
            write(policy + "/scaling_max_freq", "2000000\n");
            write(policy + "/stats/time_in_state", "1000000 0\n2000000 0\n");
        }
        write("devices/system/cpu/cpu0/cpu_capacity", "256\n");
        write("devices/system/cpu/cpu1/cpu_capacity", "768\n");
        writeStat({{0, 0}, {0, 0}});
    }

    void write(const std::string &path, const std::string &content) {
        const std::filesystem::path file = std::filesystem::path(mDir.path) / path;
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file) << content;
    }

    struct Ticks {
        int busy;
        int idle;
    };
    void writeStat(std::initializer_list<Ticks> cpus) {
        std::string stat = "cpu  1 2 3 4 5 6 7 0 0 0\n";
        int cpu = 0;
        for (const auto &[busy, idle] : cpus) {
            stat += "cpu" + std::to_string(cpu++) + " " + std::to_string(busy) + " 0 0 " +
                    std::to_string(idle) + " 0 0 0 0 0 0\n";
        }
        write("stat", stat + "intr 1 2 3\n");
    }

    static cpu_set_t cpuSet(std::initializer_list<int> cpus) {
        cpu_set_t set;
        CPU_ZERO(&set);
        for (const int cpu : cpus) {
            CPU_SET(cpu, &set);
        }
        return set;
    }

    TemporaryDir mDir;
};

TEST_F(CpuHeadroomTest, nothingBeforeTheFirstInterval) {
    CpuLoadReader reader(mDir.path, mDir.path);
    EXPECT_TRUE(reader.read().empty());
    EXPECT_TRUE(std::isnan(reader.combine({}, cpuSet({0, 1}))));
}

TEST_F(CpuHeadroomTest, busyTimeCountsAtItsFrequency) {
    CpuLoadReader reader(mDir.path, mDir.path);
    reader.read();

    // Both half busy: one at half its speed, the other at all of it
    writeStat({{10, 10}, {10, 10}});
    write("devices/system/cpu/cpufreq/policy0/stats/time_in_state", "1000000 20\n2000000 0\n");
    write("devices/system/cpu/cpufreq/policy1/stats/time_in_state", "1000000 0\n2000000 20\n");
    const CpuShares left = reader.read();
    EXPECT_FLOAT_EQ(left.at(0), 0.75f);
    EXPECT_FLOAT_EQ(left.at(1), 0.5f);

    EXPECT_FLOAT_EQ(reader.combine(left, cpuSet({0})), 75.0f);
    EXPECT_FLOAT_EQ(reader.combine(left, cpuSet({0, 1})), 56.25f);
    EXPECT_TRUE(std::isnan(reader.combine(left, cpuSet({5}))));
}

TEST_F(CpuHeadroomTest, frequencyLimitTakesHeadroom) {
    CpuLoadReader reader(mDir.path, mDir.path);
    reader.read();

    writeStat({{0, 20}, {20, 0}});
    write("devices/system/cpu/cpufreq/policy0/scaling_max_freq", "1000000\n");
    write("devices/system/cpu/cpufreq/policy1/scaling_max_freq", "1000000\n");
    const CpuShares left = reader.read();
    EXPECT_FLOAT_EQ(left.at(0), 0.5f);
    EXPECT_FLOAT_EQ(left.at(1), 0.0f);
}

TEST_F(CpuHeadroomTest, offlineCpuDoesNotCount) {
    CpuLoadReader reader(mDir.path, mDir.path);
    reader.read();

    writeStat({{0, 20}});
    const CpuShares left = reader.read();
    EXPECT_EQ(left.size(), 1u);
    EXPECT_FLOAT_EQ(reader.combine(left, cpuSet({0, 1})), 100.0f);
}

}  // namespace aidl::google::hardware::power::impl::pixel
