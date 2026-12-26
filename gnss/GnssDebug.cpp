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

#include "GnssDebug.h"

#include <algorithm>
#include <chrono>

#include "Clocks.h"
#include "Conversions.h"

namespace gts6lwifi::gnss {

using aidl::android::hardware::gnss::GnssLocation;
using aidl::android::hardware::gnss::SatellitePvt;
using ndk::ScopedAStatus;

namespace {

// The engine doesn't report how well it knows the time and its oscillator's
// frequency. These are safe guesses: the time of a fix is good to well
// within a millisecond, the system's to a second or so, and a TCXO's
// frequency to 0.5 ppm.
constexpr float kFixTimeUncertaintyNs = 1e6;
constexpr float kSystemTimeUncertaintyNs = 1e9;
constexpr float kFrequencyUncertaintyNsps = 500;

// 2017-01-01, before which Android takes no time from GNSS as sane
constexpr int64_t kMinTimeMs = 1483228800000;

}  // namespace

ScopedAStatus GnssDebug::getDebugData(DebugData* _aidl_return) {
    std::lock_guard lock(mutex_);
    DebugData data;
    data.time = {.timeEstimateMs = std::max(NowMs(), kMinTimeMs),
                 .timeUncertaintyNs = kSystemTimeUncertaintyNs,
                 .frequencyUncertaintyNsPerSec = kFrequencyUncertaintyNsps};
    if (location_) {
        const int64_t age_ns = ElapsedNs() - location_->elapsedRealtime.timestampNs;
        data.time.timeEstimateMs = location_->timestampMillis + age_ns / 1000000;
        data.time.timeUncertaintyNs = kFixTimeUncertaintyNs;
        data.position = {
                .valid = true,
                .latitudeDegrees = location_->latitudeDegrees,
                .longitudeDegrees = location_->longitudeDegrees,
                .altitudeMeters = static_cast<float>(location_->altitudeMeters),
                .speedMetersPerSec = static_cast<float>(location_->speedMetersPerSec),
                .bearingDegrees = static_cast<float>(location_->bearingDegrees),
                .horizontalAccuracyMeters = location_->horizontalAccuracyMeters,
                .verticalAccuracyMeters = location_->verticalAccuracyMeters,
                .speedAccuracyMetersPerSecond = location_->speedAccuracyMetersPerSecond,
                .bearingAccuracyDegrees = location_->bearingAccuracyDegrees,
                .ageSeconds = age_ns / 1e9f,
        };
    }
    for (auto info = satellites_.begin(); info != satellites_.end(); ++info) {
        // Once each, however many signals it has
        const auto is_same = [&info](const SatelliteInfo& other) {
            return other.source.satellite == info->source.satellite;
        };
        if (std::any_of(satellites_.begin(), info, is_same)) continue;
        SatelliteData& satellite = data.satelliteDataArray.emplace_back();
        satellite.svid = info->source.satellite.id;
        satellite.constellation = ToConstellation(info->source.satellite.system);
        satellite.ephemerisType = info->has_ephemeris ? SatelliteEphemerisType::EPHEMERIS
                                  : info->has_almanac ? SatelliteEphemerisType::ALMANAC_ONLY
                                                      : SatelliteEphemerisType::NOT_AVAILABLE;
        satellite.ephemerisSource = SatellitePvt::SatelliteEphemerisSource::OTHER;
        satellite.ephemerisHealth = !info->health_known ? SatelliteEphemerisHealth::UNKNOWN
                                    : info->healthy     ? SatelliteEphemerisHealth::GOOD
                                                        : SatelliteEphemerisHealth::BAD;
    }
    *_aidl_return = std::move(data);
    return ScopedAStatus::ok();
}

void GnssDebug::SetLocation(const GnssLocation& location) {
    std::lock_guard lock(mutex_);
    location_ = location;
}

void GnssDebug::SetSatellites(const std::vector<SatelliteInfo>& satellites) {
    std::lock_guard lock(mutex_);
    satellites_ = satellites;
}

}  // namespace gts6lwifi::gnss
