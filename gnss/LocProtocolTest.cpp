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

#include "LocProtocol.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

namespace gts6lwifi::gnss {
namespace {

using Bytes = std::vector<uint8_t>;

TEST(QmiMessageTest, BuildsRequests) {
    EXPECT_EQ(BuildQmiRequest(0x0201, kLocStop, EncodeStop()),
              (Bytes{0x00, 0x01, 0x02, 0x23, 0x00, 0x04, 0x00, 0x01, 0x01, 0x00, 0x01}));
}

TEST(QmiMessageTest, ParsesMessages) {
    const Bytes packet = {0x04,
                          0x00,
                          0x00,
                          0x24,
                          0x00,
                          0x09,
                          0x00,
                          0x01,
                          0x01,
                          0x00,
                          0x07,
                          0x02,
                          0x02,
                          0x00,
                          0x34,
                          0x12,
                          /* past its length */ 0xff};
    const auto message = ParseQmiMessage(packet);
    ASSERT_TRUE(message);
    EXPECT_EQ(message->header.type, QmiType::kIndication);
    EXPECT_EQ(message->header.message, kLocPositionReport);
    EXPECT_EQ(message->fields.Get<uint8_t>(0x01), 0x07);
    EXPECT_EQ(message->fields.Get<uint16_t>(0x02), 0x1234);
    EXPECT_EQ(message->fields.Get<uint8_t>(0x03), std::nullopt);
    // Too short for what's asked
    EXPECT_EQ(message->fields.Get<uint32_t>(0x02), std::nullopt);
}

TEST(QmiMessageTest, RefusesMalformedMessages) {
    EXPECT_FALSE(ParseQmiMessage(Bytes{0x04, 0x00, 0x00, 0x24, 0x00, 0x00}));
    EXPECT_FALSE(ParseQmiMessage(Bytes{0x04, 0x00, 0x00, 0x24, 0x00, 0x01, 0x00}));
    // A field that goes past the end, and one with half a header
    const Bytes too_long = {0x01, 0x05, 0x00, 0x01};
    EXPECT_FALSE(QmiFields(too_long).Find(0x01));
    const Bytes cut = {0x01, 0x05};
    EXPECT_FALSE(QmiFields(cut).Find(0x01));
}

TEST(QmiMessageTest, ReaderStaysAtItsFirstFailure) {
    const Bytes data = {0x01, 0x02};
    QmiReader reader(data);
    uint32_t too_much;
    uint8_t byte;
    EXPECT_FALSE(reader.Read(&too_much));
    EXPECT_FALSE(reader.Read(&byte));
}

TEST(LocProtocolTest, DecodesResponses) {
    EXPECT_EQ(DecodeResponseError(QmiFields(QmiFieldsWriter().Put(0x02, 0u).data())), std::nullopt);
    const auto error = QmiFieldsWriter().Put(0x02, uint16_t{1}, uint16_t{71});
    EXPECT_EQ(DecodeResponseError(QmiFields(error.data())), 71);
    EXPECT_NE(DecodeResponseError(QmiFields(Bytes{})), std::nullopt);
}

TEST(LocProtocolTest, DecodesPositions) {
    const auto fields = QmiFieldsWriter()
                                .Put(0x01, 0u)
                                .Put(0x02, uint8_t{1})
                                .Put(0x10, 51.5)
                                .Put(0x11, -0.125)
                                .Put(0x12, 4.5f)
                                .Put(0x18, 1.5f)
                                .Put(0x1a, std::numeric_limits<float>::quiet_NaN())
                                .Put(0x25, uint64_t{1766700000000})
                                .Put(0x2c, uint8_t{6}, uint16_t{5}, uint16_t{40}, uint16_t{70},
                                     uint16_t{207}, uint16_t{311}, uint16_t{999});
    const PositionReport report = DecodePositionReport(QmiFields(fields.data()));
    EXPECT_TRUE(report.success);
    EXPECT_EQ(report.latitude, 51.5);
    EXPECT_EQ(report.longitude, -0.125);
    EXPECT_EQ(report.horizontal_uncertainty_m, 4.5f);
    EXPECT_EQ(report.speed_mps, 1.5f);
    EXPECT_EQ(report.altitude_m, std::nullopt);  // not a number
    EXPECT_EQ(report.heading_deg, std::nullopt);
    EXPECT_EQ(report.utc_ms, 1766700000000u);
    EXPECT_EQ(report.satellites_used, (std::vector<Satellite>{{SatelliteSystem::kGps, 5},
                                                              {SatelliteSystem::kSbas, 127},
                                                              {SatelliteSystem::kGlonass, 6},
                                                              {SatelliteSystem::kBeidou, 7},
                                                              {SatelliteSystem::kGalileo, 11}}));

    const auto timeout = QmiFieldsWriter().Put(0x01, 3u);
    EXPECT_FALSE(DecodePositionReport(QmiFields(timeout.data())).success);
}

QmiWriter& PutSatellite(QmiWriter& list, uint32_t valid, SatelliteSystem system, uint16_t id) {
    return list.Write(valid, system, id, uint8_t{1}, 3u, uint8_t{0x3}, 45.0f, 180.0f, 38.5f);
}

TEST(LocProtocolTest, DecodesSatellites) {
    QmiWriter list;
    list.Write(uint8_t{5});
    PutSatellite(list, 0xff, SatelliteSystem::kGps, 12);
    PutSatellite(list, 0xff, SatelliteSystem::kGlonass, 3);
    PutSatellite(list, 0x03, SatelliteSystem::kCompass, 207);
    PutSatellite(list, 0xff, SatelliteSystem::kSbas, 500);  // no such one
    PutSatellite(list, 0x01, SatelliteSystem::kGps, 13);    // its ID isn't valid
    const auto fields = QmiFieldsWriter().Put(0x01, uint8_t{0}).Put(0x10, list);

    const auto satellites = DecodeSatelliteReport(QmiFields(fields.data()));
    ASSERT_EQ(satellites.size(), 3u);
    EXPECT_EQ(satellites[0].satellite, (Satellite{SatelliteSystem::kGps, 12}));
    EXPECT_TRUE(satellites[0].healthy);
    EXPECT_TRUE(satellites[0].has_ephemeris);
    EXPECT_TRUE(satellites[0].has_almanac);
    EXPECT_EQ(satellites[0].elevation_deg, 45);
    EXPECT_EQ(satellites[0].azimuth_deg, 180);
    EXPECT_EQ(satellites[0].cn0_dbhz, 38.5f);
    EXPECT_EQ(satellites[1].satellite, (Satellite{SatelliteSystem::kGlonass, 3}));
    EXPECT_EQ(satellites[2].satellite, (Satellite{SatelliteSystem::kBeidou, 7}));
    EXPECT_FALSE(satellites[2].health_known);
    EXPECT_EQ(satellites[2].cn0_dbhz, 0);
}

TEST(LocProtocolTest, SurvivesCutLists) {
    QmiWriter list;
    list.Write(uint8_t{200});
    PutSatellite(list, 0xff, SatelliteSystem::kGps, 12).Write(0xffu);
    const auto fields = QmiFieldsWriter().Put(0x10, list).Put(0x2c, uint8_t{9}, uint16_t{1});
    EXPECT_EQ(DecodeSatelliteReport(QmiFields(fields.data())).size(), 1u);
    EXPECT_EQ(DecodePositionReport(QmiFields(fields.data())).satellites_used.size(), 1u);
}

TEST(LocProtocolTest, DecodesNmea) {
    const std::string sentence = "$GPGGA,,,,,,0,,,,,,,,*66\r\n";
    QmiWriter text;
    text.WriteBytes({reinterpret_cast<const uint8_t*>(sentence.c_str()), sentence.size() + 1});
    EXPECT_EQ(DecodeNmea(QmiFields(QmiFieldsWriter().Put(0x01, text).data())), sentence);
    EXPECT_EQ(DecodeNmea(QmiFields(Bytes{})), "");
}

struct TestMeasurement {
    uint16_t id = 12;
    uint8_t glonass_channel = 0;
    uint64_t valid_status = 0x3f;
    uint64_t status = 0x3f;
    uint16_t cn0 = 385;
    uint16_t valid = 0xffff;
    uint8_t loss_of_lock = 0;
};

QmiFieldsWriter MeasurementPart(uint8_t part, uint8_t parts, SatelliteSystem system,
                                const std::vector<TestMeasurement>& measurements) {
    QmiWriter list;
    list.Write(static_cast<uint8_t>(measurements.size()));
    for (const TestMeasurement& m : measurements) {
        list.Write(m.id, m.glonass_channel, 3u, m.valid, uint8_t{1}, uint8_t{1}, m.valid_status,
                   m.status, m.cn0, uint16_t{0}, 0, 345678045u, 0.25f, 0.0001f, -512.5f, 0.1f,
                   uint8_t{0}, 0.0f, m.loss_of_lock, 0.0f, 0.0f, 0.0f, 1e6, uint8_t{9}, 0.0f, 0.0f);
    }
    return QmiFieldsWriter().Put(0x01, part).Put(0x02, parts).Put(0x03, system).Put(0x1b, list);
}

TEST(MeasurementAssemblerTest, PutsAnEpochTogether) {
    using TimeState = SignalMeasurement::TimeState;
    MeasurementAssembler assembler;
    auto gps = MeasurementPart(1, 2, SatelliteSystem::kGps,
                               {{},
                                {.id = 13, .status = 0x0b},
                                {.id = 14, .status = 0x01},
                                {.id = 15, .valid_status = 0},
                                {.id = 16, .cn0 = 0},
                                {.id = 17, .valid_status = ~0ull, .status = 1ull << 63}});
    gps.Put(0x10, 30.0f, 1.0f, 2u)
            .Put(0x11, uint8_t{18}, uint8_t{0})
            .Put(0x18, SatelliteSystem::kGps, uint16_t{2398}, 345678000u, 0.5f, 0.01f)
            .Put(0x1a, 1234u, uint8_t{0}, uint64_t{0}, 0u);
    EXPECT_FALSE(assembler.Add(QmiFields(gps.data())));

    const auto glonass = MeasurementPart(2, 2, SatelliteSystem::kGlonass,
                                         {{.id = 70, .glonass_channel = 1},
                                          {.id = 255, .glonass_channel = 14},
                                          {.id = 255, .glonass_channel = 0},
                                          {.id = 255, .glonass_channel = 15}});
    const auto report = assembler.Add(QmiFields(glonass.data()));
    ASSERT_TRUE(report);

    EXPECT_EQ(report->clock.gps_time_ms, 2398 * 604800000LL + 345678000);
    EXPECT_EQ(report->clock.bias_ms, 0.5f);
    EXPECT_EQ(report->clock.leap_seconds, 18);
    EXPECT_EQ(report->clock.drift_mps, 30);
    EXPECT_EQ(report->clock.counter_ms, 1234u);

    const auto& m = report->measurements;
    ASSERT_EQ(m.size(), 6u);
    EXPECT_EQ(m[0].satellite, (Satellite{SatelliteSystem::kGps, 12}));
    EXPECT_EQ(m[0].cn0_dbhz, 38.5f);
    EXPECT_EQ(m[0].time_state, TimeState::kFull);
    EXPECT_EQ(m[0].satellite_time_ns, 345678045250000);
    EXPECT_EQ(m[0].satellite_time_uncertainty_ns, 100);
    EXPECT_EQ(m[0].range_rate_mps, -512.5f);
    EXPECT_EQ(m[1].time_state, TimeState::kBitSync);
    EXPECT_EQ(m[1].satellite_time_ns, 5250000);
    EXPECT_EQ(m[2].time_state, TimeState::kCodeLock);
    EXPECT_EQ(m[2].satellite_time_ns, 250000);
    EXPECT_EQ(m[3].time_state, TimeState::kNone);
    EXPECT_EQ(m[4].satellite, (Satellite{SatelliteSystem::kGlonass, 6}));
    EXPECT_EQ(m[4].glonass_channel, -7);
    EXPECT_EQ(m[5].satellite, (Satellite{SatelliteSystem::kGlonass, 106}));
}

TEST(MeasurementAssemblerTest, TakesTheCarrierPhaseWhileItsTracked) {
    const auto part = MeasurementPart(1, 1, SatelliteSystem::kGps,
                                      {{},
                                       {.valid = 0xffff & ~0x10},
                                       {.loss_of_lock = 1},
                                       {.valid = 0xffff & ~0x80, .loss_of_lock = 1},
                                       {.valid = 0xffff & ~0x40}});
    const auto report = MeasurementAssembler().Add(QmiFields(part.data()));
    ASSERT_TRUE(report);
    const auto& m = report->measurements;
    ASSERT_EQ(m.size(), 5u);
    EXPECT_EQ(m[0].carrier_phase_cycles, 1e6);
    EXPECT_EQ(m[0].cycle_slips, 9);
    EXPECT_EQ(m[1].carrier_phase_cycles, std::nullopt);
    EXPECT_EQ(m[2].carrier_phase_cycles, std::nullopt);
    // Without the flag, whether it's lost isn't known
    EXPECT_EQ(m[3].carrier_phase_cycles, 1e6);
    EXPECT_EQ(m[4].cycle_slips, std::nullopt);
}

TEST(MeasurementAssemblerTest, DropsEpochsWithLostParts) {
    MeasurementAssembler assembler;
    const auto first = MeasurementPart(1, 3, SatelliteSystem::kGps, {{}});
    const auto last = MeasurementPart(3, 3, SatelliteSystem::kBeidou, {{.id = 201}});
    const auto only = MeasurementPart(1, 1, SatelliteSystem::kGps, {{}, {.id = 13}});
    EXPECT_FALSE(assembler.Add(QmiFields(first.data())));
    EXPECT_FALSE(assembler.Add(QmiFields(last.data())));
    EXPECT_FALSE(assembler.Add(QmiFields(first.data())));
    const auto report = assembler.Add(QmiFields(only.data()));
    ASSERT_TRUE(report);
    EXPECT_EQ(report->measurements.size(), 2u);
}

TEST(MeasurementAssemblerTest, TakesNoUncertainTime) {
    MeasurementAssembler assembler;
    auto part = MeasurementPart(1, 1, SatelliteSystem::kGps, {});
    part.Put(0x18, SatelliteSystem::kGps, uint16_t{2398}, 345678000u, 0.5f, 100.0f);
    const auto report = assembler.Add(QmiFields(part.data()));
    ASSERT_TRUE(report);
    EXPECT_EQ(report->clock.gps_time_ms, std::nullopt);
}

TEST(LocProtocolTest, EncodesSessions) {
    const auto fields_of = [](const SessionConfig& config) { return EncodeStart(config); };
    const Bytes periodic = fields_of({.interval_ms = 5000, .accuracy_m = 500});
    EXPECT_EQ(QmiFields(periodic).Get<uint8_t>(0x01), 1);
    EXPECT_EQ(QmiFields(periodic).Get<uint32_t>(0x10), 1u);
    EXPECT_EQ(QmiFields(periodic).Get<uint32_t>(0x11), 2u);
    EXPECT_EQ(QmiFields(periodic).Get<uint32_t>(0x13), 5000u);
    uint32_t power_mode, time_between_measurements;
    ASSERT_TRUE(QmiFields(periodic).Get(0x1a, &power_mode, &time_between_measurements));
    EXPECT_EQ(power_mode, 2u);
    EXPECT_EQ(time_between_measurements, 0u);
    const Bytes full_tracking = fields_of({.full_tracking = true});
    EXPECT_EQ(QmiFields(full_tracking).Get<uint32_t>(0x1a), 1u);
    const Bytes single = fields_of({.single = true});
    EXPECT_EQ(QmiFields(single).Get<uint32_t>(0x10), 2u);
    EXPECT_EQ(QmiFields(single).Get<uint32_t>(0x11), 3u);
}

TEST(LocProtocolTest, EncodesGeofences) {
    const Bytes add = EncodeAddGeofence(
            {.latitude = 51.5, .longitude = -0.125, .radius_m = 100, .responsiveness_s = 5});
    double latitude, longitude;
    uint32_t radius;
    ASSERT_TRUE(QmiFields(add).Get(0x02, &latitude, &longitude, &radius));
    EXPECT_EQ(latitude, 51.5);
    EXPECT_EQ(longitude, -0.125);
    EXPECT_EQ(radius, 100u);
    EXPECT_EQ(QmiFields(add).Get<uint8_t>(0x03), 3);
    EXPECT_EQ(QmiFields(add).Get<uint32_t>(0x12), 5u);
    EXPECT_EQ(QmiFields(EncodePauseGeofence(7, true)).Get<uint32_t>(0x01), 7u);
    EXPECT_EQ(QmiFields(EncodePauseGeofence(7, true)).Get<uint32_t>(0x10), 2u);
    EXPECT_EQ(QmiFields(EncodePauseGeofence(7, false)).Get<uint32_t>(0x10), 1u);
}

TEST(LocProtocolTest, DecodesGeofenceBreaches) {
    auto fields = QmiFieldsWriter().Put(0x01, 7u).Put(0x02, 1u);
    auto breach = DecodeGeofenceBreach(QmiFields(fields.data()));
    ASSERT_TRUE(breach);
    EXPECT_EQ(breach->modem_id, 7u);
    EXPECT_TRUE(breach->entered);
    EXPECT_FALSE(breach->position.success);

    fields.Put(0x10, uint64_t{1766700000000}, 51.5, -0.125, 3.0f, 4.0f, 0.0f, uint8_t{0}, 1.0f,
               uint8_t{1}, 30.0f, uint8_t{0}, 0.0f, uint8_t{0}, 0.0f, uint8_t{1}, 90.0f);
    breach = DecodeGeofenceBreach(QmiFields(fields.data()));
    ASSERT_TRUE(breach);
    EXPECT_EQ(breach->position.utc_ms, 1766700000000u);
    EXPECT_EQ(breach->position.longitude, -0.125);
    EXPECT_EQ(breach->position.horizontal_uncertainty_m, 5);
    EXPECT_EQ(breach->position.speed_mps, std::nullopt);
    EXPECT_EQ(breach->position.altitude_m, 30);
    EXPECT_EQ(breach->position.heading_deg, 90);

    const auto unknown = QmiFieldsWriter().Put(0x01, 7u).Put(0x02, 3u);
    EXPECT_FALSE(DecodeGeofenceBreach(QmiFields(unknown.data())));
}

TEST(LocProtocolTest, DecodesBatches) {
    const auto write = [](QmiWriter* list, uint64_t valid) {
        list->Write(1u, valid, 51.5, -0.125, 4.0f, 1.5f, 0.5f, 30.0f, 0.0f, 90.0f, 2.0f, 1u,
                    uint64_t{1766700000000}, 0.0f, 0.0f, 6.0f, uint8_t{68}, uint16_t{2398}, 5u);
    };
    QmiWriter list;
    list.Write(uint8_t{3});  // one more than there are
    write(&list, 0x2400 | 0x7);
    write(&list, 0x1ff);
    const auto fields = QmiFieldsWriter().Put(0x10, 3u).Put(0x11, list);
    const auto reports = DecodeReadBatch(QmiFields(fields.data()));
    ASSERT_EQ(reports.size(), 2u);
    EXPECT_EQ(reports[0].latitude, 51.5);
    EXPECT_EQ(reports[0].horizontal_uncertainty_m, 4);
    EXPECT_EQ(reports[0].vertical_uncertainty_m, 6);
    EXPECT_EQ(reports[0].speed_mps, std::nullopt);
    EXPECT_EQ(reports[0].utc_ms, 1766700000000u);
    EXPECT_EQ(reports[1].heading_uncertainty_deg, 2);
    EXPECT_EQ(reports[1].altitude_m, 30);
    EXPECT_EQ(reports[1].utc_ms, std::nullopt);
    EXPECT_TRUE(DecodeReadBatch(QmiFields(Bytes{})).empty());
}

TEST(LocProtocolTest, EncodesBatching) {
    const Bytes fields = EncodeStartBatching({.interval_ms = 60000});
    EXPECT_EQ(QmiFields(fields).Get<uint32_t>(0x10), 60000u);
    EXPECT_FALSE(QmiFields(fields).Find(0x13));
    const Bytes far = EncodeStartBatching({.interval_ms = 1000, .min_distance_m = 50});
    EXPECT_EQ(QmiFields(far).Get<uint32_t>(0x13), 50u);
}

TEST(LocProtocolTest, InjectsNoMoreAccuratePositionsThanStock) {
    const Bytes fields = EncodeInjectPosition(51.5, -0.125, 20);
    EXPECT_EQ(QmiFields(fields).Get<float>(0x12), 1000);
    EXPECT_EQ(QmiFields(fields).Get<float>(0x1e), 20);
    EXPECT_EQ(QmiFields(EncodeInjectPosition(0, 0, 3000)).Get<float>(0x12), 3000);
}

TEST(LocProtocolTest, EncodesOrbitParts) {
    const Bytes data = {0xaa, 0xbb, 0xcc};
    EXPECT_EQ(EncodeInjectOrbitsPart(kLocInjectXtra, 1027, 2, 2, data),
              (Bytes{0x01, 0x04, 0x00, 0x03, 0x04, 0x00, 0x00,           // the file's size
                     0x02, 0x02, 0x00, 0x02, 0x00,                       // parts
                     0x03, 0x02, 0x00, 0x02, 0x00,                       // this one
                     0x04, 0x05, 0x00, 0x03, 0x00, 0xaa, 0xbb, 0xcc}));  // its data
    const Bytes orbits = EncodeInjectOrbitsPart(kLocInjectOrbits, 1027, 2, 2, data);
    EXPECT_EQ(QmiFields(orbits).Get<uint32_t>(0x10), 0u);
}

TEST(LocProtocolTest, EncodesDeletions) {
    EXPECT_EQ(EncodeDeleteAllAssistance(), (Bytes{0x01, 0x01, 0x00, 0x01}));

    const Bytes time = EncodeDeleteAssistance(kAssistTime | kAssistPosition);
    EXPECT_EQ(QmiFields(time).Get<uint8_t>(0x01), 0);
    EXPECT_EQ(QmiFields(time).Get<uint64_t>(0x11), 0xc00u);
    EXPECT_FALSE(QmiFields(time).Find(0x10));
    EXPECT_FALSE(QmiFields(time).Find(0x12));

    const Bytes ephemeris = EncodeDeleteAssistance(kAssistEphemeris);
    auto list = QmiFields(ephemeris).Find(0x10);
    ASSERT_TRUE(list);
    EXPECT_EQ(list->RemainingText().size(), 1u + 64 * 7);
    uint8_t count, orbits;
    uint16_t id;
    uint32_t system;
    ASSERT_TRUE(list->Read(&count, &id, &system, &orbits));
    EXPECT_EQ(count, 64);
    EXPECT_EQ(id, 1);
    EXPECT_EQ(system, 1u);
    EXPECT_EQ(orbits, 1);
    EXPECT_EQ(QmiFields(ephemeris).Find(0x14)->RemainingText().size(), 1u + 37 * 3);
    EXPECT_FALSE(QmiFields(ephemeris).Find(0x11));
}

}  // namespace
}  // namespace gts6lwifi::gnss
