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

#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace aidl::android::hardware::health::gts6lwifi {

// Measures the battery's full charge, for its health: the fuel gauge
// doesn't learn it (stock's driver doesn't report one either). Over a
// charge, the charge that goes into the battery is counted from its
// current, sampled at each health update (every minute while plugged in);
// over a rise of at least kMinRise percent, that charge over the rise is
// the full charge. Each measurement moves the estimate a quarter of the
// way, which is kept in a file across reboots.
//
// A charge is dropped if the samples stop for longer than kMaxGapNs (the
// HAL wasn't running), and a measurement outside half to one and a tenth
// times the design capacity is dropped too.
class CapacityEstimator {
  public:
    static constexpr int kMinRise = 40;
    static constexpr int64_t kMaxGapNs = 180'000'000'000;

    // |path| is the file, in a directory that has to exist
    explicit CapacityEstimator(std::string path);

    // Takes a sample: the gauge's level (percent), the battery's current
    // (uA, positive charging), whether the battery is charging, the
    // design capacity (uAh), and the time (CLOCK_BOOTTIME, ns).
    // Thread-safe.
    void update(int level, int currentUa, bool charging, int designUah, int64_t nowNs);

    // The estimate in uAh, 0 if there is none yet. Thread-safe.
    int fullChargeUah();

    // The estimate as a percent of |designUah|, 0 if there is none yet
    int stateOfHealth(int designUah);

  private:
    bool loadLocked();
    void finishLocked(int level, int designUah);

    std::mutex lock_;
    const std::string path_;
    bool loaded_ = false;
    int64_t estimate_uah_ = 0;

    // The charge being counted
    bool counting_ = false;
    int start_level_ = 0;
    int last_level_ = 0;
    int64_t last_ns_ = 0;
    int last_ua_ = 0;
    int64_t charge_uas_ = 0;  // uA * s
};

}  // namespace aidl::android::hardware::health::gts6lwifi
