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

#include <algorithm>
#include <cerrno>
#include <cstdint>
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

AgeCompensation::AgeCompensation(std::string chargeVoltagePath)
    : charge_voltage_path_(std::move(chargeVoltagePath)) {}

size_t AgeCompensation::stepFor(int cycles) {
    size_t step = 0;
    while (step + 1 < kAgeSteps.size() && kAgeSteps[step + 1].cycles <= cycles) step++;
    return step;
}

size_t AgeCompensation::update(int cycles) {
    std::lock_guard<std::mutex> lock(lock_);

    const size_t step = stepFor(cycles);
    if (written_ == step) return step;

    const int microvolts = kAgeSteps[step].floatMillivolts * 1000;
    if (!WriteStringToFile(std::to_string(microvolts), charge_voltage_path_)) {
        if (!write_failed_) PLOG(ERROR) << "Cannot write " << charge_voltage_path_;
        write_failed_ = true;
        return step;
    }
    LOG(INFO) << "Battery age step " << step << " (" << cycles << " cycles): charged to "
              << kAgeSteps[step].floatMillivolts << " mV";
    written_ = step;
    write_failed_ = false;
    return step;
}

int AgeCompensation::scaleLevel(int level, size_t step) {
    if (step == 0 || step >= kAgeSteps.size()) return level;

    const int64_t scaled =
            (static_cast<int64_t>(level) * kAgeSteps[0].maxCharge + kAgeSteps[step].maxCharge / 2) /
            kAgeSteps[step].maxCharge;
    return static_cast<int>(std::min<int64_t>(scaled, 100));
}

int ReadStockCycles(const std::string& path) {
    std::string content;
    if (!ReadFileToString(path, &content)) {
        if (errno != ENOENT) PLOG(WARNING) << "Cannot read stock's charge cycles from " << path;
        return 0;
    }

    int64_t discharged;
    if (!ParseInt(Trim(content), &discharged, int64_t{0}, int64_t{100000000})) {
        LOG(WARNING) << "Invalid stock charge cycles in " << path;
        return 0;
    }
    LOG(INFO) << "Stock's charge cycles: " << discharged / 100;
    return static_cast<int>(discharged / 100);
}

}  // namespace aidl::android::hardware::health::gts6lwifi
