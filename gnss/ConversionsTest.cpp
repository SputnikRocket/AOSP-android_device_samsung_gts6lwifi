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
using aidl::android::hardware::gnss::SatellitePvt;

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
    const SatelliteSignal gps = {{SatelliteSystem::kGps, 5}, Signal::kGpsL1Ca};
    const SatelliteSignal gps_l5 = {{SatelliteSystem::kGps, 5}, Signal::kGpsL5};
    const auto infos =
            ToSvInfos({{.source = gps, .has_ephemeris = true, .cn0_dbhz = 40}, {.source = gps_l5}},
                      {gps}, kElapsedNs);
    ASSERT_EQ(infos.size(), 2u);
    EXPECT_EQ(infos[0].svid, 5);
    EXPECT_EQ(infos[0].cN0Dbhz, 45);
    EXPECT_EQ(infos[0].basebandCN0DbHz, 40);
    EXPECT_EQ(infos[1].cN0Dbhz, 0);
    EXPECT_EQ(infos[0].svFlag, static_cast<int>(Flags::HAS_CARRIER_FREQUENCY) |
                                       static_cast<int>(Flags::HAS_EPHEMERIS_DATA) |
                                       static_cast<int>(Flags::USED_IN_FIX));
    EXPECT_EQ(infos[0].signalType->constellation, GnssConstellationType::GPS);
    EXPECT_EQ(infos[1].signalType->constellation, GnssConstellationType::GPS);
    EXPECT_EQ(infos[1].carrierFrequencyHz, 1176450000);
    EXPECT_EQ(infos[1].svFlag, static_cast<int>(Flags::HAS_CARRIER_FREQUENCY));
}

TEST(ConversionsTest, KnowsTheSignals) {
    EXPECT_EQ(ToSignalType(Signal::kGpsL1Ca).carrierFrequencyHz, 1575.42e6);
    EXPECT_EQ(ToSignalType(Signal::kGpsL5).carrierFrequencyHz, 1176.45e6);
    EXPECT_EQ(ToSignalType(Signal::kGpsL5).codeType, "Q");
    EXPECT_EQ(ToSignalType(Signal::kGlonassG1, -4).carrierFrequencyHz, 1599.75e6);
    EXPECT_EQ(ToSignalType(Signal::kGlonassG2, -4).carrierFrequencyHz, 1244.25e6);
    EXPECT_EQ(ToSignalType(Signal::kBeidouB1i).carrierFrequencyHz, 1561.098e6);
    EXPECT_EQ(ToSignalType(Signal::kBeidouB1i).codeType, "I");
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
            {.source = {{SatelliteSystem::kGps, 7}, Signal::kGpsL1Ca},
             .cn0_dbhz = 41,
             .time_state = SignalMeasurement::TimeState::kFull,
             .satellite_time_ns = 1234567,
             .range_rate_mps = -300},
            {.source = {{SatelliteSystem::kGlonass, 6}, Signal::kGlonassG1},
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

TEST(MeasurementConverterTest, FollowsTheCarrierPhase) {
    using M = GnssMeasurement;
    const auto at = [](uint32_t counter_ms, std::optional<double> cycles, uint8_t slips) {
        MeasurementReport report;
        report.clock.counter_ms = counter_ms;
        report.measurements = {{.source = {{SatelliteSystem::kGps, 7}, Signal::kGpsL1Ca},
                                .cn0_dbhz = 40,
                                .carrier_phase_cycles = cycles,
                                .cycle_slips = slips}};
        return report;
    };
    MeasurementConverter converter;
    const auto convert = [&converter](const MeasurementReport& report) {
        return converter.Convert(report, kElapsedNs).measurements.at(0);
    };
    const M first = convert(at(1000, 1000, 3));
    EXPECT_EQ(first.accumulatedDeltaRangeState, M::ADR_STATE_VALID | M::ADR_STATE_RESET);
    EXPECT_NEAR(first.accumulatedDeltaRangeM, 190.294, 0.001);
    EXPECT_NEAR(first.accumulatedDeltaRangeUncertaintyM, 0.0012, 0.0001);
    EXPECT_EQ(convert(at(2000, 1100, 3)).accumulatedDeltaRangeState, M::ADR_STATE_VALID);
    EXPECT_EQ(convert(at(3000, 1200, 4)).accumulatedDeltaRangeState,
              M::ADR_STATE_VALID | M::ADR_STATE_CYCLE_SLIP);
    EXPECT_EQ(convert(at(4000, std::nullopt, 4)).accumulatedDeltaRangeState, M::ADR_STATE_UNKNOWN);
    EXPECT_EQ(convert(at(5000, 1400, 4)).accumulatedDeltaRangeState,
              M::ADR_STATE_VALID | M::ADR_STATE_RESET);
    // The receiver restarted
    EXPECT_EQ(convert(at(100, 1500, 4)).accumulatedDeltaRangeState,
              M::ADR_STATE_VALID | M::ADR_STATE_RESET);
    // What happens in between counts too
    converter.Skip(at(200, 1550, 4), kElapsedNs);
    EXPECT_EQ(convert(at(300, 1550, 4)).accumulatedDeltaRangeState, M::ADR_STATE_VALID);
    converter.Skip(at(400, 1550, 5), kElapsedNs);
    EXPECT_EQ(convert(at(500, 1550, 5)).accumulatedDeltaRangeState,
              M::ADR_STATE_VALID | M::ADR_STATE_CYCLE_SLIP);
    converter.Skip(at(600, std::nullopt, 5), kElapsedNs);
    EXPECT_EQ(convert(at(700, 1550, 5)).accumulatedDeltaRangeState,
              M::ADR_STATE_VALID | M::ADR_STATE_RESET);
    converter.Skip(at(100, 1550, 5), kElapsedNs);
    EXPECT_EQ(convert(at(800, 1550, 5)).accumulatedDeltaRangeState,
              M::ADR_STATE_VALID | M::ADR_STATE_RESET);
    converter.ForgetPhases();
    EXPECT_EQ(convert(at(1100, 1600, 4)).accumulatedDeltaRangeState,
              M::ADR_STATE_VALID | M::ADR_STATE_RESET);
}

TEST(MeasurementConverterTest, KeepsASatellitesSignalsApart) {
    using M = GnssMeasurement;
    const Satellite galileo = {SatelliteSystem::kGalileo, 7};
    MeasurementReport report;
    report.full_tracking = true;
    report.clock.counter_ms = 1000;
    report.measurements = {{.source = {galileo, Signal::kGalileoE1},
                            .time_state = SignalMeasurement::TimeState::kBitSync,
                            .carrier_phase_cycles = 1000,
                            .cycle_slips = 1},
                           {.source = {galileo, Signal::kGalileoE5a},
                            .time_state = SignalMeasurement::TimeState::kBitSync,
                            .carrier_phase_cycles = 1000,
                            .cycle_slips = 2}};
    MeasurementConverter converter;
    converter.Convert(report, kElapsedNs);
    report.clock.counter_ms = 2000;
    report.measurements[1].cycle_slips = 3;
    const GnssData data = converter.Convert(report, kElapsedNs);
    EXPECT_TRUE(data.isFullTracking);
    EXPECT_EQ(data.measurements[0].accumulatedDeltaRangeState, M::ADR_STATE_VALID);
    EXPECT_EQ(data.measurements[0].state,
              M::STATE_CODE_LOCK | M::STATE_GAL_E1BC_CODE_LOCK | M::STATE_BIT_SYNC);
    EXPECT_NEAR(data.measurements[1].accumulatedDeltaRangeM, 254.828, 0.001);
    EXPECT_EQ(data.measurements[1].accumulatedDeltaRangeState,
              M::ADR_STATE_VALID | M::ADR_STATE_CYCLE_SLIP);
    EXPECT_EQ(data.measurements[1].state,
              M::STATE_CODE_LOCK | M::STATE_BIT_SYNC | M::STATE_2ND_CODE_LOCK);
}

TEST(MeasurementConverterTest, ConvertsGainsAndBiases) {
    using M = GnssMeasurement;
    MeasurementReport report;
    report.delays.gps_galileo = {.ms = 2e-5f, .uncertainty_ms = 1e-6f};
    report.delays.galileo_e1_e5a = {.ms = 1e-5f, .uncertainty_ms = 2e-6f};
    report.delays.gps_l1_l5 = {.ms = -1e-5f};
    report.measurements = {
            {.source = {{SatelliteSystem::kGps, 7}, Signal::kGpsL1Ca}},
            {.source = {{SatelliteSystem::kGps, 7}, Signal::kGpsL5}},
            {.source = {{SatelliteSystem::kGalileo, 7}, Signal::kGalileoE1}},
            {.source = {{SatelliteSystem::kGalileo, 7}, Signal::kGalileoE5a}},
            {.source = {{SatelliteSystem::kGlonass, 7}, Signal::kGlonassG1}},
    };
    report.gains = {{SatelliteSystem::kGps, Signal::kGpsL5, 12.5f}};
    const GnssData data = MeasurementConverter().Convert(report, kElapsedNs);
    constexpr int kBoth = M::HAS_FULL_ISB | M::HAS_FULL_ISB_UNCERTAINTY;
    const auto& m = data.measurements;
    EXPECT_EQ(m[0].flags & kBoth, kBoth);
    EXPECT_EQ(m[0].fullInterSignalBiasNs, 0);
    EXPECT_EQ(m[1].flags & kBoth, int{M::HAS_FULL_ISB});
    EXPECT_NEAR(m[1].fullInterSignalBiasNs, 10, 1e-4);
    EXPECT_NEAR(m[2].fullInterSignalBiasNs, -20, 1e-4);
    EXPECT_NEAR(m[2].fullInterSignalBiasUncertaintyNs, 1, 1e-4);
    EXPECT_NEAR(m[3].fullInterSignalBiasNs, -30, 1e-4);
    EXPECT_NEAR(m[3].fullInterSignalBiasUncertaintyNs, 3, 1e-4);
    EXPECT_EQ(m[4].flags & kBoth, 0);
    ASSERT_EQ(data.gnssAgcs.size(), 1u);
    EXPECT_EQ(data.gnssAgcs[0].agcLevelDb, 12.5);
    EXPECT_EQ(data.gnssAgcs[0].constellation, GnssConstellationType::GPS);
    EXPECT_EQ(data.gnssAgcs[0].carrierFrequencyHz, 1176450000);
}

TEST(MeasurementConverterTest, PlacesSatellites) {
    using M = GnssMeasurement;
    const SatelliteOrbit orbit = {
            .satellite = {SatelliteSystem::kGps, 7},
            .reference_time_s = 604790,  // ten seconds before the week's end
            .position_m = {{{2e7, 100, 1, 0}, {1e7, 0, 0, 0}, {-1e7, -200, 0, 0}}},
            .clock_bias_ms = {0.25, 1e-6, 0, 0},
            .uncertainty_m = 2.5,
            .ionosphere_m = 5,
            .ionosphere_mps = 0.5,
            .troposphere_m = -1,
            .issue_of_data = 300,
            .source = SatelliteOrbit::Source::kSatellite};
    MeasurementReport report;
    report.clock.gps_time_ms = 2399 * 604800000LL + 10070;
    report.measurements = {{.source = {{SatelliteSystem::kGps, 7}, Signal::kGpsL1Ca},
                            .time_state = SignalMeasurement::TimeState::kFull,
                            .satellite_time_ns = 10'000'000'000 + 250'020}};
    MeasurementConverter converter;
    const auto convert = [&] { return converter.Convert(report, kElapsedNs).measurements.at(0); };
    EXPECT_FALSE(convert().flags & M::HAS_SATELLITE_PVT);
    converter.SetOrbit({.satellite = orbit.satellite});
    EXPECT_FALSE(convert().flags & M::HAS_SATELLITE_PVT);
    converter.SetOrbit(orbit);

    const M m = convert();
    ASSERT_TRUE(m.flags & M::HAS_SATELLITE_PVT);
    const SatellitePvt& pvt = m.satellitePvt;
    EXPECT_EQ(pvt.flags, SatellitePvt::HAS_POSITION_VELOCITY_CLOCK_INFO | SatellitePvt::HAS_IONO);
    EXPECT_NEAR(pvt.satPosEcef.posXMeters, 2e7 + 2000 + 400, 1e-3);
    EXPECT_NEAR(pvt.satPosEcef.posZMeters, -1e7 - 4000, 1e-3);
    EXPECT_EQ(pvt.satPosEcef.ureMeters, 2.5);
    EXPECT_NEAR(pvt.satVelEcef.velXMps, 140, 1e-5);
    EXPECT_NEAR(pvt.satClockInfo.satTimeCorrectionMeters, 74954.1, 0.1);
    EXPECT_NEAR(pvt.satClockInfo.satClkDriftMps, 0.2998, 1e-4);
    EXPECT_NEAR(pvt.ionoDelayMeters, 15, 1e-5);
    EXPECT_EQ(pvt.timeOfEphemerisSeconds, 2398 * 604800LL + 604790);
    EXPECT_EQ(pvt.issueOfDataEphemeris, 0);
    EXPECT_EQ(pvt.ephemerisSource, SatellitePvt::SatelliteEphemerisSource::DEMODULATED);

    // Too long after, not known well enough, or another satellite's
    report.measurements[0].satellite_time_ns = 200'000'000'000;
    EXPECT_FALSE(convert().flags & M::HAS_SATELLITE_PVT);
    report.measurements[0].satellite_time_ns = 10'000'000'000;
    report.measurements[0].time_state = SignalMeasurement::TimeState::kBitSync;
    EXPECT_FALSE(convert().flags & M::HAS_SATELLITE_PVT);
    report.measurements[0].time_state = SignalMeasurement::TimeState::kFull;
    report.measurements[0].source.satellite.id = 8;
    EXPECT_FALSE(convert().flags & M::HAS_SATELLITE_PVT);
}

TEST(ConversionsTest, DatesPastLocations) {
    PositionReport report;
    EXPECT_EQ(ToPastLocation(report, kElapsedNs, 5000).elapsedRealtime.timestampNs, kElapsedNs);
    report.utc_ms = 4000;
    const GnssLocation location = ToPastLocation(report, 10'000'000'000, 5000);
    EXPECT_EQ(location.timestampMillis, 4000);
    EXPECT_EQ(location.elapsedRealtime.timestampNs, 9'000'000'000);
    // From the future, and from before boot
    EXPECT_EQ(ToPastLocation(report, 10'000'000'000, 3000).elapsedRealtime.timestampNs,
              10'000'000'000);
    EXPECT_EQ(ToPastLocation(report, 10'000'000'000, 1000000).elapsedRealtime.timestampNs, 0);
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
