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

#include "CapacityEstimator.h"

#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <utility>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>

namespace aidl::android::hardware::health::gts6lwifi {

using ::android::base::ParseInt;
using ::android::base::ReadFileToString;
using ::android::base::Trim;
using ::android::base::WriteStringToFile;

namespace {

constexpr int64_t kNsPerSecond = 1'000'000'000;
constexpr int64_t kSecondsPerHour = 3600;

}  // namespace

CapacityEstimator::CapacityEstimator(std::string path) : path_(std::move(path)) {}

void CapacityEstimator::update(int level, int currentUa, bool charging, int designUah,
                               int64_t nowNs) {
    std::lock_guard<std::mutex> lock(lock_);

    loadLocked();
    // 0 is also the level of a battery the fuel gauge has no reading for
    if (!charging || level < 1 || level > 100) {
        if (counting_) finishLocked(last_level_, designUah);
        counting_ = false;
        return;
    }

    if (!counting_ || nowNs < last_ns_ || nowNs - last_ns_ > kMaxGapNs) {
        // A new charge; after a gap, what was missed can't be counted
        counting_ = true;
        start_level_ = level;
        charge_uas_ = 0;
    } else {
        // The mean of the two samples' currents, over the time between
        charge_uas_ += (static_cast<int64_t>(currentUa) + last_ua_) * (nowNs - last_ns_) /
                       (2 * kNsPerSecond);
    }
    last_level_ = level;
    last_ua_ = currentUa;
    last_ns_ = nowNs;
}

int CapacityEstimator::fullChargeUah() {
    std::lock_guard<std::mutex> lock(lock_);

    loadLocked();
    return static_cast<int>(estimate_uah_);
}

int CapacityEstimator::stateOfHealth(int designUah) {
    const int full = fullChargeUah();
    if (full <= 0 || designUah <= 0) return 0;
    return std::min(
            100, static_cast<int>((static_cast<int64_t>(full) * 100 + designUah / 2) / designUah));
}

// The charge ended at |level|: a measurement, if it rose far enough
void CapacityEstimator::finishLocked(int level, int designUah) {
    const int rise = level - start_level_;
    if (rise < kMinRise || charge_uas_ <= 0) return;

    const int64_t full = charge_uas_ * 100 / (rise * kSecondsPerHour);
    if (designUah > 0 && (full < designUah / 2 || full > designUah * 11 / 10)) {
        LOG(WARNING) << "Measured a full charge of " << full << " uAh from " << start_level_
                     << " to " << level << " %, out of range: dropped";
        return;
    }

    estimate_uah_ = estimate_uah_ > 0 ? (estimate_uah_ * 3 + full) / 4 : full;
    LOG(INFO) << "Measured a full charge of " << full << " uAh from " << start_level_ << " to "
              << level << " %; estimate " << estimate_uah_ << " uAh";
    if (loaded_ && !WriteStringToFile(std::to_string(estimate_uah_) + "\n", path_)) {
        PLOG(ERROR) << "Cannot keep the full charge estimate in " << path_;
    }
}

// The estimate kept; none until /data is there
bool CapacityEstimator::loadLocked() {
    if (loaded_) return true;

    std::string content;
    if (!ReadFileToString(path_, &content)) {
        if (errno != ENOENT) {
            PLOG(ERROR) << "Cannot read the full charge estimate from " << path_;
            return false;
        }
        // The directory, created by init with /data
        const std::string dir = path_.substr(0, path_.find_last_of('/'));
        if (access(dir.c_str(), W_OK)) return false;
        loaded_ = true;
        return true;
    }

    int64_t estimate;
    if (ParseInt(Trim(content), &estimate, int64_t{1}, int64_t{100'000'000})) {
        estimate_uah_ = estimate;
        LOG(INFO) << "Full charge estimate: " << estimate_uah_ << " uAh";
    } else {
        LOG(ERROR) << "Invalid full charge estimate in " << path_ << ", measuring again";
    }
    loaded_ = true;
    return true;
}

}  // namespace aidl::android::hardware::health::gts6lwifi
