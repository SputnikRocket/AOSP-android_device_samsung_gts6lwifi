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

#include <algorithm>
#include <cmath>
#include <utility>

namespace gts6lwifi::gnss {

namespace {

// Android asks for one session at a time
constexpr uint8_t kSessionId = 1;

constexpr uint8_t kFieldResult = 0x02;  // of all QMI responses

constexpr uint32_t kSessionSuccess = 0;

enum Recurrence : uint32_t {
    kRecurrencePeriodic = 1,
    kRecurrenceSingle = 2,
};

enum Accuracy : uint32_t {
    kAccuracyLow = 1,
    kAccuracyMedium = 2,
    kAccuracyHigh = 3,
};

constexpr uint32_t kIntermediateReportsOff = 2;
constexpr uint32_t kAltitudeAssumedOff = 2;
constexpr uint32_t kModeStandalone = 4;

enum NmeaType : uint32_t {
    kNmeaGga = 0x1,
    kNmeaRmc = 0x2,
    kNmeaGsv = 0x4,
    kNmeaGsa = 0x8,
    kNmeaVtg = 0x10,
    kNmeaGlonassGsv = 0x80,
    kNmeaCombinedGsa = 0x100,
    kNmeaCombinedGns = 0x200,
};

enum MeasurementSystems : uint64_t {
    kMeasureGps = 0x1,
    kMeasureGlonass = 0x2,
    kMeasureBeidou = 0x4,
    kMeasureGalileo = 0x8,
};

// Which fields of a satellite's entry are valid
enum SatelliteValid : uint32_t {
    kValidSystem = 0x1,
    kValidId = 0x2,
    kValidHealth = 0x4,
    kValidDataMask = 0x10,
    kValidElevation = 0x20,
    kValidAzimuth = 0x40,
    kValidSnr = 0x80,
};

enum SatelliteDataMask : uint8_t {
    kHasEphemeris = 0x1,
    kHasAlmanac = 0x2,
};

constexpr uint8_t kHealthy = 1;

// What's known of a measured satellite's time
enum MeasurementStatus : uint64_t {
    kStatusSubMs = 0x1,
    kStatusSubBit = 0x2,
    kStatusMs = 0x4,
    kStatusBitEdge = 0x8,
    kStatusDontUse = 0xffc0000000000000,
};

// Which of a measurement's other fields are valid
enum MeasurementValid : uint16_t {
    kValidCarrierPhase = 0x10,
    kValidCycleSlips = 0x40,
    kValidLossOfLock = 0x80,
};

constexpr uint16_t kWeekUnknown = 65535;
constexpr int64_t kMsPerWeek = 7 * 24 * 3600 * 1000LL;
constexpr int64_t kMsPerBit = 20;
// Stock doesn't take the receiver's time if it's less certain than this
constexpr float kMaxTimeUncertaintyMs = 15;

constexpr uint8_t kGlonassChannelOffset = 7;
constexpr int kGlonassUnknown = 255;

// Stock says a position it injects is no more accurate than this
constexpr float kMinInjectedUncertaintyM = 1000;
constexpr uint8_t kConfidencePercent = 68;

// Later modems have larger satellite IDs for the newer systems. The IDs of
// GLONASS and SBAS satellites follow NMEA in some messages, but in others
// they're the systems' own.
SatelliteSystem SystemFromId(int id) {
    if (id >= 1 && id <= 32) return SatelliteSystem::kGps;
    if (id >= 33 && id <= 64) return SatelliteSystem::kSbas;
    if (id >= 65 && id <= 96) return SatelliteSystem::kGlonass;
    if (id >= 120 && id <= 151) return SatelliteSystem::kSbas;
    if (id >= 193 && id <= 200) return SatelliteSystem::kQzss;
    if (id >= 201 && id <= 263) return SatelliteSystem::kBeidou;
    if (id >= 301 && id <= 336) return SatelliteSystem::kGalileo;
    if (id >= 401 && id <= 414) return SatelliteSystem::kNavic;
    return SatelliteSystem::kUnknown;
}

std::optional<Satellite> ToSatellite(SatelliteSystem system, int id) {
    int max = 0;
    int min = 1;
    switch (system) {
        case SatelliteSystem::kGps:
            max = 32;
            break;
        case SatelliteSystem::kGalileo:
            if (id > 300) id -= 300;
            max = 36;
            break;
        case SatelliteSystem::kSbas:
            if (id >= 33 && id <= 64) id += 87;
            min = 120;
            max = 151;
            break;
        case SatelliteSystem::kCompass:
        case SatelliteSystem::kBeidou:
            system = SatelliteSystem::kBeidou;
            if (id > 200) id -= 200;
            max = 63;
            break;
        case SatelliteSystem::kGlonass:
            if (id > 64) id -= 64;
            max = 25;
            break;
        case SatelliteSystem::kQzss:
            min = 193;
            max = 200;
            break;
        case SatelliteSystem::kNavic:
            if (id > 400) id -= 400;
            max = 14;
            break;
        case SatelliteSystem::kUnknown:
            return std::nullopt;
    }
    if (id < min || id > max) return std::nullopt;
    return Satellite{system, id};
}

int64_t MsToNs(double ms) {
    return std::llround(ms * 1e6);
}

std::optional<SignalMeasurement> ReadMeasurement(SatelliteSystem system, QmiReader* reader,
                                                 bool* ok) {
    uint16_t id, valid_mask, cn0, rf_loss;
    uint8_t glonass_channel, health, data_mask, accel_valid, loss_of_lock, cycle_slip;
    uint32_t tracking, sat_ms;
    uint64_t valid_status, status;
    int32_t latency;
    float sub_ms, uncertainty_ms, doppler, doppler_uncertainty, accel, multipath, fine_speed;
    float fine_speed_uncertainty, azimuth, elevation;
    double carrier_phase;
    *ok = reader->Read(&id, &glonass_channel, &tracking, &valid_mask, &health, &data_mask,
                       &valid_status, &status, &cn0, &rf_loss, &latency, &sat_ms, &sub_ms,
                       &uncertainty_ms, &doppler, &doppler_uncertainty, &accel_valid, &accel,
                       &loss_of_lock, &multipath, &fine_speed, &fine_speed_uncertainty,
                       &carrier_phase, &cycle_slip, &azimuth, &elevation);
    if (!*ok) return std::nullopt;

    status &= valid_status;
    if (cn0 == 0 || status & kStatusDontUse) return std::nullopt;

    SignalMeasurement m;
    if (system == SatelliteSystem::kGlonass && glonass_channel <= 2 * kGlonassChannelOffset) {
        m.glonass_channel = glonass_channel - kGlonassChannelOffset;
    }
    if (std::optional<Satellite> satellite = ToSatellite(system, id)) {
        m.satellite = *satellite;
    } else if (id == kGlonassUnknown && m.glonass_channel) {
        // Android's ID for a GLONASS satellite of which only the channel is known
        m.satellite = {system, 100 + *m.glonass_channel};
    } else {
        return std::nullopt;
    }

    m.cn0_dbhz = cn0 / 10.0f;
    if (status & kStatusMs) {
        m.time_state = SignalMeasurement::TimeState::kFull;
        m.satellite_time_ns = sat_ms * 1000000LL + MsToNs(sub_ms);
    } else if ((status & kStatusBitEdge) && (status & kStatusSubBit)) {
        m.time_state = SignalMeasurement::TimeState::kBitSync;
        m.satellite_time_ns = (sat_ms % kMsPerBit) * 1000000LL + MsToNs(sub_ms);
    } else if (status & kStatusSubMs) {
        m.time_state = SignalMeasurement::TimeState::kCodeLock;
        m.satellite_time_ns = MsToNs(sub_ms);
    }
    if (m.time_state != SignalMeasurement::TimeState::kNone) {
        m.satellite_time_uncertainty_ns = MsToNs(uncertainty_ms);
    }
    m.range_rate_mps = doppler;
    m.range_rate_uncertainty_mps = doppler_uncertainty;
    const bool lost = (valid_mask & kValidLossOfLock) && loss_of_lock != 0;
    if ((valid_mask & kValidCarrierPhase) && !lost && std::isfinite(carrier_phase)) {
        m.carrier_phase_cycles = carrier_phase;
        if (valid_mask & kValidCycleSlips) m.cycle_slips = cycle_slip;
    }
    return m;
}

void DecodeClock(const QmiFields& fields, ReceiverClock* clock) {
    float drift, drift_uncertainty;
    if (fields.Get(0x10, &drift, &drift_uncertainty)) {
        clock->drift_mps = drift;
        clock->drift_uncertainty_mps = drift_uncertainty;
    }
    if (auto leap_seconds = fields.Get<uint8_t>(0x11)) clock->leap_seconds = *leap_seconds;

    SatelliteSystem system;
    uint16_t week;
    uint32_t week_ms;
    float bias_ms, uncertainty_ms;
    if (fields.Get(0x18, &system, &week, &week_ms, &bias_ms, &uncertainty_ms) &&
        system == SatelliteSystem::kGps && week != kWeekUnknown && std::isfinite(bias_ms) &&
        uncertainty_ms <= kMaxTimeUncertaintyMs) {
        clock->gps_time_ms = week * kMsPerWeek + week_ms;
        clock->bias_ms = bias_ms;
        clock->bias_uncertainty_ms = uncertainty_ms;
    }
    if (auto counter_ms = fields.Get<uint32_t>(0x1a)) clock->counter_ms = *counter_ms;
}

template <typename T>
std::optional<T> Finite(std::optional<T> value) {
    return value && std::isfinite(*value) ? value : std::nullopt;
}

}  // namespace

const char* ToString(LocStatus status) {
    switch (status) {
        case LocStatus::kSuccess:
            return "success";
        case LocStatus::kGeneralFailure:
            return "general failure";
        case LocStatus::kUnsupported:
            return "unsupported";
        case LocStatus::kInvalidParameter:
            return "invalid parameter";
        case LocStatus::kEngineBusy:
            return "engine busy";
        case LocStatus::kPhoneOffline:
            return "modem offline";
        case LocStatus::kTimeout:
            return "timed out in the modem";
        case LocStatus::kConfigNotSupported:
            return "configuration not supported";
        case LocStatus::kInsufficientMemory:
            return "insufficient memory";
        case LocStatus::kMaxGeofences:
            return "too many geofences";
        case LocStatus::kXtraVersionCheckFailed:
            return "wrong version of the orbit data";
        case LocStatus::kRejected:
            return "rejected";
        case LocStatus::kNoAnswer:
            return "no answer";
        case LocStatus::kDisconnected:
            return "the location service went away";
    }
    return "unknown status";
}

std::optional<uint16_t> DecodeResponseError(const QmiFields& fields) {
    constexpr uint16_t kMalformedMessage = 1;
    uint16_t result, error;
    if (!fields.Get(kFieldResult, &result, &error)) return kMalformedMessage;
    if (result == 0) return std::nullopt;
    return error;
}

LocStatus DecodeStatus(const QmiFields& fields) {
    return fields.Get<LocStatus>(0x01).value_or(LocStatus::kGeneralFailure);
}

PositionReport DecodePositionReport(const QmiFields& fields) {
    PositionReport report;
    report.success = fields.Get<uint32_t>(0x01) == kSessionSuccess;
    report.latitude = Finite(fields.Get<double>(0x10));
    report.longitude = Finite(fields.Get<double>(0x11));
    report.horizontal_uncertainty_m = Finite(fields.Get<float>(0x12));
    report.speed_mps = Finite(fields.Get<float>(0x18));
    report.speed_uncertainty_mps = Finite(fields.Get<float>(0x19));
    report.altitude_m = Finite(fields.Get<float>(0x1a));
    report.vertical_uncertainty_m = Finite(fields.Get<float>(0x1c));
    report.heading_deg = Finite(fields.Get<float>(0x20));
    report.heading_uncertainty_deg = Finite(fields.Get<float>(0x21));
    report.utc_ms = fields.Get<uint64_t>(0x25);

    if (std::optional<QmiReader> reader = fields.Find(0x2c)) {
        uint8_t count = 0;
        reader->Read(&count);
        uint16_t id;
        for (int i = 0; i < count && reader->Read(&id); i++) {
            if (auto satellite = ToSatellite(SystemFromId(id), id)) {
                report.satellites_used.push_back(*satellite);
            }
        }
    }
    return report;
}

std::vector<SatelliteInfo> DecodeSatelliteReport(const QmiFields& fields) {
    std::vector<SatelliteInfo> satellites;
    std::optional<QmiReader> reader = fields.Find(0x10);
    if (!reader) return satellites;

    uint8_t count = 0;
    reader->Read(&count);
    for (int i = 0; i < count; i++) {
        uint32_t valid, tracking;
        SatelliteSystem system;
        uint16_t id;
        uint8_t health, data_mask;
        float elevation, azimuth, snr;
        if (!reader->Read(&valid, &system, &id, &health, &tracking, &data_mask, &elevation,
                          &azimuth, &snr)) {
            break;
        }
        if (!(valid & kValidSystem) || !(valid & kValidId)) continue;
        std::optional<Satellite> satellite = ToSatellite(system, id);
        if (!satellite) continue;

        SatelliteInfo info;
        info.satellite = *satellite;
        info.health_known = valid & kValidHealth;
        info.healthy = info.health_known && health == kHealthy;
        if (valid & kValidDataMask) {
            info.has_ephemeris = data_mask & kHasEphemeris;
            info.has_almanac = data_mask & kHasAlmanac;
        }
        if (valid & kValidElevation) info.elevation_deg = elevation;
        if (valid & kValidAzimuth) info.azimuth_deg = azimuth;
        if (valid & kValidSnr) info.cn0_dbhz = snr;
        satellites.push_back(info);
    }
    return satellites;
}

std::string DecodeNmea(const QmiFields& fields) {
    std::optional<QmiReader> reader = fields.Find(0x01);
    if (!reader) return {};
    // The modem may count the string's terminator
    std::string_view text = reader->RemainingText();
    return std::string(text.substr(0, text.find('\0')));
}

std::optional<OrbitLimits> DecodeOrbitsRequest(const QmiFields& fields) {
    OrbitLimits limits;
    if (!fields.Get(0x01, &limits.max_file_size, &limits.max_part_size)) return std::nullopt;
    return limits;
}

std::optional<MeasurementReport> MeasurementAssembler::Add(const QmiFields& fields) {
    const std::optional<uint8_t> part = fields.Get<uint8_t>(0x01);
    const std::optional<uint8_t> parts = fields.Get<uint8_t>(0x02);
    const std::optional<SatelliteSystem> system = fields.Get<SatelliteSystem>(0x03);
    if (!part || !parts || !system) return std::nullopt;

    if (*part != last_part_ + 1) {
        // The last epoch's end got lost, or this one's start
        report_ = {};
        last_part_ = 0;
        if (*part != 1) return std::nullopt;
    }
    last_part_ = *part;

    DecodeClock(fields, &report_.clock);
    if (std::optional<QmiReader> reader = fields.Find(0x1b)) {
        uint8_t count = 0;
        reader->Read(&count);
        bool ok = true;
        for (int i = 0; i < count && ok; i++) {
            if (auto measurement = ReadMeasurement(*system, &*reader, &ok)) {
                report_.measurements.push_back(*measurement);
            }
        }
    }
    if (*part < *parts) return std::nullopt;

    last_part_ = 0;
    return std::exchange(report_, {});
}

std::vector<uint8_t> EncodeRegisterEvents(uint64_t events) {
    return QmiFieldsWriter().Put(0x01, events).data();
}

std::vector<uint8_t> EncodeStart(const SessionConfig& config) {
    uint32_t accuracy = kAccuracyLow;
    if (config.accuracy_m <= 100) {
        accuracy = kAccuracyHigh;
    } else if (config.accuracy_m <= 1000) {
        accuracy = kAccuracyMedium;
    }
    return QmiFieldsWriter()
            .Put(0x01, kSessionId)
            .Put(0x10, config.single ? kRecurrenceSingle : kRecurrencePeriodic)
            .Put(0x11, accuracy)
            .Put(0x12, kIntermediateReportsOff)
            .Put(0x13, config.interval_ms)
            .Put(0x15, kAltitudeAssumedOff)
            .data();
}

std::vector<uint8_t> EncodeStop() {
    return QmiFieldsWriter().Put(0x01, kSessionId).data();
}

std::vector<uint8_t> EncodeInjectTime(int64_t utc_ms, uint32_t uncertainty_ms) {
    return QmiFieldsWriter()
            .Put(0x01, static_cast<uint64_t>(utc_ms))
            .Put(0x02, uncertainty_ms)
            .data();
}

std::vector<uint8_t> EncodeInjectPosition(double latitude, double longitude, float accuracy_m) {
    return QmiFieldsWriter()
            .Put(0x10, latitude)
            .Put(0x11, longitude)
            .Put(0x12, std::max(accuracy_m, kMinInjectedUncertaintyM))
            .Put(0x13, kConfidencePercent)
            .Put(0x1e, accuracy_m)
            .Put(0x1f, kConfidencePercent)
            .data();
}

std::vector<uint8_t> EncodeSetEngineLock(LocLock lock) {
    return QmiFieldsWriter().Put(0x01, lock).data();
}

std::vector<uint8_t> EncodeSetNmeaTypes() {
    const uint32_t types = kNmeaGga | kNmeaRmc | kNmeaGsv | kNmeaGsa | kNmeaVtg | kNmeaGlonassGsv |
                           kNmeaCombinedGsa | kNmeaCombinedGns;
    return QmiFieldsWriter().Put(0x01, types).data();
}

std::vector<uint8_t> EncodeSetStandaloneMode() {
    return QmiFieldsWriter().Put(0x01, kModeStandalone).data();
}

std::vector<uint8_t> EncodeSetMeasurementSystems() {
    const uint64_t systems = kMeasureGps | kMeasureGlonass | kMeasureBeidou | kMeasureGalileo;
    return QmiFieldsWriter().Put(0x10, systems).data();
}

std::vector<uint8_t> EncodeInjectOrbitsPart(LocMessage message, uint32_t total_size, uint16_t parts,
                                            uint16_t part, std::span<const uint8_t> data) {
    QmiFieldsWriter fields;
    fields.Put(0x01, total_size)
            .Put(0x02, parts)
            .Put(0x03, part)
            .Put(0x04, QmiWriter().Write(static_cast<uint16_t>(data.size())).WriteBytes(data));
    if (message == kLocInjectOrbits) {
        constexpr uint32_t kFormatXtra = 0;
        fields.Put(0x10, kFormatXtra);
    }
    return fields.data();
}

std::vector<uint8_t> EncodeDeleteAllAssistance() {
    return QmiFieldsWriter().Put(0x01, uint8_t{1}).data();
}

std::vector<uint8_t> EncodeDeleteAssistance(uint32_t data) {
    // The bits for GPS, GLONASS, SBAS and BeiDou, where there's one for each
    static constexpr struct {
        AssistanceData data;
        uint64_t bits;
    } kDataBits[] = {
            {kAssistPosition, 0x400},
            {kAssistTime, 0x800},
            {kAssistIonosphere, 0x1000},
            {kAssistUtc, 0x2000},
            {kAssistHealth, 0x4000},
            {kAssistSatelliteDirections, 0x1 | 0x10 | 0x100 | 0x80000},
            {kAssistSatelliteSteering, 0x2 | 0x20 | 0x200 | 0x100000},
            {kAssistSensitivity, 0x8000},
            {kAssistIntegrity, 0x10000},
    };
    constexpr uint32_t kAllCellData = 0x3ff;

    QmiFieldsWriter fields;
    fields.Put(0x01, uint8_t{0});

    const uint8_t orbits = (data & kAssistEphemeris ? kHasEphemeris : 0) |
                           (data & kAssistAlmanac ? kHasAlmanac : 0);
    if (orbits) {
        // GPS, then GLONASS
        QmiWriter list;
        list.Write(uint8_t{64});
        for (uint16_t id = 1; id <= 32; id++) list.Write(id, SatelliteSystem::kGps, orbits);
        for (uint16_t id = 65; id <= 96; id++) list.Write(id, SatelliteSystem::kGlonass, orbits);
        fields.Put(0x10, list);
    }

    uint64_t bits = 0;
    for (const auto& entry : kDataBits) {
        if (data & entry.data) bits |= entry.bits;
    }
    if (bits) fields.Put(0x11, bits);

    if (data & kAssistCells) fields.Put(0x12, kAllCellData);

    if (orbits) {
        QmiWriter list;
        list.Write(uint8_t{37});
        for (uint16_t id = 201; id <= 237; id++) list.Write(id, orbits);
        fields.Put(0x14, list);
    }
    return fields.data();
}

}  // namespace gts6lwifi::gnss
