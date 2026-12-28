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

#pragma once

#include <android-base/thread_annotations.h>
#include <sched.h>

#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace aidl::google::hardware::power::impl::pixel {

// A share of each CPU's highest speed, by CPU number
using CpuShares = std::map<int, float>;

// Reads how much of their speed the CPUs had left: what their frequency limit
// allows, less the time they were busy at the frequency they ran at.
class CpuLoadReader {
  public:
    explicit CpuLoadReader(const std::string &sysfs = "/sys", const std::string &procfs = "/proc");

    // What was left since the call before, without the CPUs that are offline
    CpuShares read();

    // What the CPUs' shares are of the speed of all of them, a big CPU counting
    // for more than a small one, in percent. NaN without any of the CPUs.
    float combine(const CpuShares &shares, const cpu_set_t &cpus) const;

  private:
    struct Policy {
        std::string path;
        std::vector<int> cpus;
        int64_t maxKhz = 0;
        std::map<int64_t, int64_t> ticksAtKhz;
    };
    struct CpuTicks {
        int64_t busy = 0;
        int64_t total = 0;
    };

    std::map<int, CpuTicks> readTicks() const;
    static float readSpeed(Policy *policy);

    const std::string mProcStat;
    std::vector<Policy> mPolicies;
    std::map<int, int64_t> mCapacities;
    std::map<int, CpuTicks> mTicks;
};

// Keeps the CPUs' headroom of the last seconds, while something asks for it
class CpuHeadroomMonitor {
  public:
    static constexpr std::chrono::milliseconds kInterval{200};
    static constexpr std::chrono::milliseconds kMaxWindow{10000};

    ~CpuHeadroomMonitor();

    // In percent of the CPUs' highest speed. NaN until there is a first value,
    // an interval after the first call in a while.
    float get(const cpu_set_t &cpus, std::chrono::milliseconds window, bool average);

  private:
    using Clock = std::chrono::steady_clock;

    void run();

    std::mutex mMutex;
    CpuLoadReader mReader GUARDED_BY(mMutex);
    std::deque<CpuShares> mHistory GUARDED_BY(mMutex);  // newest first
    Clock::time_point mLastRequest GUARDED_BY(mMutex);
    bool mRunning GUARDED_BY(mMutex) = false;
    bool mStopping GUARDED_BY(mMutex) = false;
    std::thread mThread GUARDED_BY(mMutex);
};

}  // namespace aidl::google::hardware::power::impl::pixel
