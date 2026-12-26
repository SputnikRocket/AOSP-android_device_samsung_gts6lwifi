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

#include "Conversions.h"

#include <gtest/gtest.h>

namespace gts6lwifi::gnss {
namespace {

using aidl::android::hardware::gnss::ElapsedRealtime;
using aidl::android::hardware::gnss::GnssClock;
using aidl::android::hardware::gnss::GnssConstellationType;
using aidl::android::hardware::gnss::GnssData;
using aidl::android::hardware::gnss::GnssLocation;
using aidl::android::hardware::gnss::GnssMeasurement;
using aidl::android::hardware::gnss::IGnss;
using aidl::android::hardware::gnss::IGnssCallback;

constexpr int64_t kElapsedNs = 5'000'000'000;
constexpr int64_t kNowMs = 1766700000000;

TEST(ConversionsTest, FlagsWhatALocationHas) {
    PositionReport report = {.success = true, .latitude = 51.5, .longitude = -0.125};
    report.horizontal_uncertainty_m = 4;
    GnssLocation location = ToLocation(report, kElapsedNs, kNowMs);
    EXPECT_EQ(location.gnssLocationFlags,
              GnssLocation::HAS_LAT_LONG | GnssLocation::HAS_HORIZONTAL_ACCURACY);
    EXPECT_EQ(location.latitudeDegrees, 51.5);
    EXPECT_EQ(location.longitudeDegrees, -0.125);
    EXPECT_EQ(location.horizontalAccuracyMeters, 4);
    EXPECT_EQ(location.timestampMillis, kNowMs);
    EXPECT_EQ(location.elapsedRealtime.flags, ElapsedRealtime::HAS_TIMESTAMP_NS);
    EXPECT_EQ(location.elapsedRealtime.timestampNs, kElapsedNs);

    report.utc_ms = kNowMs - 40;
    report.heading_deg = 90;
    location = ToLocation(report, kElapsedNs, kNowMs);
    EXPECT_EQ(location.timestampMillis, kNowMs - 40);
    EXPECT_TRUE(location.gnssLocationFlags & GnssLocation::HAS_BEARING);
    EXPECT_FALSE(location.gnssLocationFlags & GnssLocation::HAS_BEARING_ACCURACY);
}

TEST(ConversionsTest, MarksTheSatellitesInUse) {
    using Flags = IGnssCallback::GnssSvFlags;
    const Satellite gps = {SatelliteSystem::kGps, 5};
    const Satellite galileo = {SatelliteSystem::kGalileo, 5};
    const auto infos = ToSvInfos(
            {{.satellite = gps, .has_ephemeris = true, .cn0_dbhz = 40}, {.satellite = galileo}},
            {gps}, kElapsedNs);
    ASSERT_EQ(infos.size(), 2u);
    EXPECT_EQ(infos[0].svid, 5);
    EXPECT_EQ(infos[0].cN0Dbhz, 40);
    EXPECT_EQ(infos[0].svFlag, static_cast<int>(Flags::HAS_CARRIER_FREQUENCY) |
                                       static_cast<int>(Flags::HAS_EPHEMERIS_DATA) |
                                       static_cast<int>(Flags::USED_IN_FIX));
    EXPECT_EQ(infos[0].signalType->constellation, GnssConstellationType::GPS);
    EXPECT_EQ(infos[1].signalType->constellation, GnssConstellationType::GALILEO);
    EXPECT_EQ(infos[1].svFlag, static_cast<int>(Flags::HAS_CARRIER_FREQUENCY));
}

TEST(ConversionsTest, KnowsTheSignals) {
    EXPECT_EQ(ToSignalType(SatelliteSystem::kGps).carrierFrequencyHz, 1575.42e6);
    EXPECT_EQ(ToSignalType(SatelliteSystem::kGlonass, -4).carrierFrequencyHz, 1599.75e6);
    EXPECT_EQ(ToSignalType(SatelliteSystem::kBeidou).carrierFrequencyHz, 1561.098e6);
    EXPECT_EQ(ToSignalType(SatelliteSystem::kBeidou).codeType, "I");
}

TEST(MeasurementConverterTest, ConvertsTheClock) {
    const int64_t gps_ms = 2398 * 604800000LL + 345678000;
    MeasurementReport report;
    report.clock.counter_ms = 1000;
    report.clock.gps_time_ms = gps_ms;
    report.clock.bias_ms = 0.25f;
    MeasurementConverter converter;
    const GnssClock clock = converter.Convert(report, kElapsedNs).clock;
    EXPECT_EQ(clock.gnssClockFlags,
              GnssClock::HAS_FULL_BIAS | GnssClock::HAS_BIAS | GnssClock::HAS_BIAS_UNCERTAINTY);
    EXPECT_EQ(clock.timeNs, 1'000'000'000);
    // GPS time is the milliseconds minus the bias
    EXPECT_EQ(clock.timeNs - clock.fullBiasNs, gps_ms * 1000000 - 250000);
    EXPECT_EQ(clock.biasNs, 0);
}

TEST(MeasurementConverterTest, CountsTheClocksJumps) {
    const auto at = [](std::optional<uint32_t> counter_ms) {
        MeasurementReport report;
        report.clock.counter_ms = counter_ms;
        return report;
    };
    MeasurementConverter converter;
    EXPECT_EQ(converter.Convert(at(1000), kElapsedNs).clock.hwClockDiscontinuityCount, 0);
    EXPECT_EQ(converter.Convert(at(2000), kElapsedNs).clock.hwClockDiscontinuityCount, 0);
    EXPECT_EQ(converter.Convert(at(500), kElapsedNs).clock.hwClockDiscontinuityCount, 1);
    const GnssClock none = converter.Convert(at(std::nullopt), kElapsedNs).clock;
    EXPECT_EQ(none.hwClockDiscontinuityCount, 2);
    EXPECT_EQ(none.timeNs, kElapsedNs);
}

TEST(MeasurementConverterTest, ConvertsMeasurements) {
    MeasurementReport report;
    report.measurements = {
            {.satellite = {SatelliteSystem::kGps, 7},
             .cn0_dbhz = 41,
             .time_state = SignalMeasurement::TimeState::kFull,
             .satellite_time_ns = 1234567,
             .range_rate_mps = -300},
            {.satellite = {SatelliteSystem::kGlonass, 6},
             .glonass_channel = -4,
             .time_state = SignalMeasurement::TimeState::kFull},
    };
    const GnssData data = MeasurementConverter().Convert(report, kElapsedNs);
    ASSERT_EQ(data.measurements.size(), 2u);
    EXPECT_EQ(data.measurements[0].state,
              GnssMeasurement::STATE_CODE_LOCK | GnssMeasurement::STATE_BIT_SYNC |
                      GnssMeasurement::STATE_SUBFRAME_SYNC | GnssMeasurement::STATE_TOW_DECODED);
    EXPECT_EQ(data.measurements[0].receivedSvTimeInNs, 1234567);
    EXPECT_EQ(data.measurements[0].pseudorangeRateMps, -300);
    EXPECT_EQ(data.measurements[1].signalType.carrierFrequencyHz, 1599.75e6);
    EXPECT_EQ(data.measurements[1].state, GnssMeasurement::STATE_CODE_LOCK |
                                                  GnssMeasurement::STATE_BIT_SYNC |
                                                  GnssMeasurement::STATE_GLO_STRING_SYNC |
                                                  GnssMeasurement::STATE_GLO_TOD_DECODED);
}

TEST(ConversionsTest, MapsAidingData) {
    using Data = IGnss::GnssAidingData;
    EXPECT_EQ(ToAssistanceData(Data::EPHEMERIS), uint32_t{kAssistEphemeris});
    EXPECT_EQ(ToAssistanceData(static_cast<Data>(static_cast<int>(Data::TIME) |
                                                 static_cast<int>(Data::CELLDB_INFO))),
              kAssistTime | kAssistCells);
}

}  // namespace
}  // namespace gts6lwifi::gnss
