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

#define LOG_TAG "powerhal-libperfmgr"

#include "CpuHeadroom.h"

#include <pthread.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>

namespace aidl::google::hardware::power::impl::pixel {

namespace {

// The sampling stops when nothing asked for this long: more than the longest
// window, so that someone who asks once per window finds it filled
constexpr std::chrono::seconds kKeepRunning{15};

int64_t readNumber(const std::string &path, int64_t fallback) {
    int64_t value;
    std::ifstream file(path);
    return file >> value ? value : fallback;
}

}  // namespace

CpuLoadReader::CpuLoadReader(const std::string &sysfs, const std::string &procfs)
    : mProcStat(procfs + "/stat") {
    const std::string cpuDir = sysfs + "/devices/system/cpu/";

    // A policy, which is named for its first CPU, holds the CPUs that share a clock
    for (int first = 0; first < CPU_SETSIZE;) {
        Policy policy;
        policy.path = cpuDir + "cpufreq/policy" + std::to_string(first);
        std::ifstream related(policy.path + "/related_cpus");
        for (int cpu; related >> cpu;) {
            policy.cpus.push_back(cpu);
        }
        if (policy.cpus.empty()) {
            break;
        }
        first = policy.cpus.back() + 1;
        policy.maxKhz = readNumber(policy.path + "/cpuinfo_max_freq", 0);

        for (const int cpu : policy.cpus) {
            mCapacities[cpu] =
                    readNumber(cpuDir + "cpu" + std::to_string(cpu) + "/cpu_capacity", 1024);
        }
        mPolicies.push_back(std::move(policy));
    }
}

std::map<int, CpuLoadReader::CpuTicks> CpuLoadReader::readTicks() const {
    std::map<int, CpuTicks> ticks;
    std::ifstream stat(mProcStat);
    for (std::string line; std::getline(stat, line) && line.starts_with("cpu");) {
        std::istringstream fields(line.substr(3));
        // The first line, "cpu ", is the sum of the others
        int cpu;
        int64_t user, nice, system, idle, iowait, irq, softirq;
        if (line[3] == ' ' ||
            !(fields >> cpu >> user >> nice >> system >> idle >> iowait >> irq >> softirq)) {
            continue;
        }
        const int64_t busy = user + nice + system + irq + softirq;
        ticks[cpu] = {.busy = busy, .total = busy + idle + iowait};
    }
    return ticks;
}

// The average frequency since the call before, as a share of the highest
float CpuLoadReader::readSpeed(Policy *policy) {
    double weighted = 0;
    int64_t total = 0;

    std::ifstream stats(policy->path + "/stats/time_in_state");
    for (int64_t khz, ticks; stats >> khz >> ticks;) {
        int64_t &before = policy->ticksAtKhz[khz];
        const int64_t spent = std::max<int64_t>(ticks - before, 0);
        before = ticks;
        weighted += static_cast<double>(khz) * spent;
        total += spent;
    }
    if (total == 0 || policy->maxKhz <= 0) {
        return 1.0f;
    }
    return std::min(static_cast<float>(weighted / total / policy->maxKhz), 1.0f);
}

CpuShares CpuLoadReader::read() {
    CpuShares left;
    std::map<int, CpuTicks> ticks = readTicks();

    for (Policy &policy : mPolicies) {
        const float speed = readSpeed(&policy);
        const int64_t limitKhz = readNumber(policy.path + "/scaling_max_freq", policy.maxKhz);
        const float limit =
                policy.maxKhz > 0 ? static_cast<float>(limitKhz) / policy.maxKhz : 1.0f;

        for (const int cpu : policy.cpus) {
            const auto now = ticks.find(cpu);
            const auto before = mTicks.find(cpu);
            if (now == ticks.end() || before == mTicks.end()) {
                continue;
            }
            const int64_t total = now->second.total - before->second.total;
            if (total <= 0) {
                continue;
            }
            const float busy = static_cast<float>(now->second.busy - before->second.busy) / total;
            left[cpu] = std::clamp(limit - std::clamp(busy, 0.0f, 1.0f) * speed, 0.0f, 1.0f);
        }
    }
    mTicks = std::move(ticks);
    return left;
}

float CpuLoadReader::combine(const CpuShares &shares, const cpu_set_t &cpus) const {
    float sum = 0;
    int64_t capacities = 0;
    for (const auto &[cpu, share] : shares) {
        if (CPU_ISSET(cpu, &cpus)) {
            const int64_t capacity = mCapacities.at(cpu);
            sum += share * capacity;
            capacities += capacity;
        }
    }
    if (capacities == 0) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    return std::clamp(100.0f * sum / capacities, 0.0f, 100.0f);
}

CpuHeadroomMonitor::~CpuHeadroomMonitor() {
    std::thread thread;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mStopping = true;
        thread = std::move(mThread);
    }
    if (thread.joinable()) {
        thread.join();
    }
}

float CpuHeadroomMonitor::get(const cpu_set_t &cpus, std::chrono::milliseconds window,
                              bool average) {
    std::lock_guard<std::mutex> lock(mMutex);

    mLastRequest = Clock::now();
    if (!mRunning) {
        // The thread before gave up the lock as its last step
        if (mThread.joinable()) {
            mThread.join();
        }
        mReader.read();  // where the first interval starts
        mRunning = true;
        mThread = std::thread(&CpuHeadroomMonitor::run, this);
    }

    float sum = 0;
    float lowest = std::numeric_limits<float>::infinity();
    int count = 0;
    const auto intervals = std::clamp(window, kInterval, kMaxWindow) / kInterval;
    for (auto shares = mHistory.begin();
         shares != mHistory.end() && shares - mHistory.begin() < intervals; ++shares) {
        const float headroom = mReader.combine(*shares, cpus);
        if (!std::isnan(headroom)) {
            sum += headroom;
            lowest = std::min(lowest, headroom);
            count++;
        }
    }
    if (count == 0) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    return average ? sum / count : lowest;
}

void CpuHeadroomMonitor::run() {
    pthread_setname_np(pthread_self(), "CpuHeadroom");

    while (true) {
        std::this_thread::sleep_for(kInterval);

        std::lock_guard<std::mutex> lock(mMutex);
        if (mStopping || Clock::now() - mLastRequest > kKeepRunning) {
            mHistory.clear();
            mRunning = false;
            return;
        }
        mHistory.push_front(mReader.read());
        if (mHistory.size() > static_cast<size_t>(kMaxWindow / kInterval)) {
            mHistory.pop_back();
        }
    }
}

}  // namespace aidl::google::hardware::power::impl::pixel
