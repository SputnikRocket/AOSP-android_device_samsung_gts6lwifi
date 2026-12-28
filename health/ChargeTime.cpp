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

#include <algorithm>
#include <array>
#include <cstdint>

namespace aidl::android::hardware::health::gts6lwifi {

namespace {

// The end of a charge, at a constant voltage: the current that is left of it
// at a level (tenths of a percent), and the time from there to full
struct TailPoint {
    int ma;
    int level;
    int seconds;
};

// Stock's (fuelgauge,cv_data in Samsung's device tree for the SM-T860)
constexpr std::array<TailPoint, 15> kTail = {{
        {3011, 860, 1740},
        {2984, 870, 1672},
        {2815, 880, 1582},
        {2704, 890, 1514},
        {2545, 900, 1427},
        {2377, 910, 1332},
        {2232, 920, 1224},
        {2051, 930, 1116},
        {1905, 940, 1002},
        {1720, 950, 842},
        {1541, 960, 711},
        {1397, 970, 563},
        {1262, 980, 383},
        {1102, 990, 173},
        {680, 1000, 0},
}};

// The battery's charge for that (fuelgauge,ttf_capacity)
constexpr int64_t kCapacityMah = 6050;

// With less, the battery hardly charges: a time would mean nothing
constexpr int kMinCurrentMa = 100;

constexpr int kFullLevel = 1000;
constexpr int64_t kSecondsPerHour = 3600;

int SecondsToFull(int level, int chargeMa) {
    // Where the current starts to fall
    auto point = std::find_if(kTail.begin(), kTail.end() - 1,
                              [=](const TailPoint& p) { return chargeMa >= p.ma; });
    if (level <= point->level) {
        return point->seconds + static_cast<int>(kCapacityMah * (point->level - level) *
                                                 kSecondsPerHour / kFullLevel / chargeMa);
    }

    // Past that: between the two points around the level
    point = std::find_if(point, kTail.end() - 1,
                         [=](const TailPoint& p) { return level <= p.level; });
    const auto before = point - 1;
    return point->seconds + (before->seconds - point->seconds) * (point->level - level) /
                                    (point->level - before->level);
}

}  // namespace

int ChargeTimeSeconds(int level, int target, int chargeMa) {
    if (level < 0 || target > kFullLevel || chargeMa < kMinCurrentMa) return -1;
    if (level >= target) return 0;
    return SecondsToFull(level, chargeMa) - SecondsToFull(target, chargeMa);
}

}  // namespace aidl::android::hardware::health::gts6lwifi
