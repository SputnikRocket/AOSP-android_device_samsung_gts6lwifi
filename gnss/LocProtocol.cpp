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
#include <bit>
#include <cmath>
#include <utility>

namespace gts6lwifi::gnss {

namespace {

// Android asks for one session at a time
constexpr uint8_t kSessionId = 1;

// Some requests want an ID, for their answers to have it too. One at a time is
// sent, so they need no telling apart.
constexpr uint32_t kTransactionId = 1;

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

// Stock doesn't use the low power mode for longer intervals
constexpr uint32_t kMaxLowPowerIntervalMs = 8 * 60 * 1000;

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

enum SystemsMask : uint64_t {
    kGpsBit = 0x1,
    kGlonassBit = 0x2,
    kBeidouBit = 0x4,
    kGalileoBit = 0x8,
    kQzssBit = 0x10,
    kNavicBit = 0x20,
    kAllSystems = kGpsBit | kGlonassBit | kBeidouBit | kGalileoBit | kQzssBit | kNavicBit,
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

enum GeofenceAlert : uint32_t {
    kAlertGnssUnavailable = 1,
    kAlertGnssAvailable = 2,
};

enum GeofenceBreachType : uint32_t {
    kBreachEntering = 1,
    kBreachLeaving = 2,
};

constexpr uint8_t kReportEnteringAndLeaving = 0x1 | 0x2;

enum GeofenceState : uint32_t {
    kGeofenceActive = 1,
    kGeofenceSuspended = 2,
};

// Which fields of a position in a batch are valid
enum BatchedValid : uint64_t {
    kBatchedLatitude = 0x1,
    kBatchedLongitude = 0x2,
    kBatchedHorizontalUncertainty = 0x4,
    kBatchedSpeed = 0x8,
    kBatchedSpeedUncertainty = 0x10,
    kBatchedAltitude = 0x20,
    kBatchedHeading = 0x80,
    kBatchedHeadingUncertainty = 0x100,
    kBatchedUtc = 0x400,
    kBatchedVerticalUncertainty = 0x2000,
};

// Of an epoch: as many as stock takes
constexpr size_t kMaxMeasurements = 128;

constexpr uint16_t kWeekUnknown = 65535;
constexpr int64_t kMsPerWeek = 7 * 24 * 3600 * 1000LL;
constexpr int64_t kMsPerBit = 20;
// Stock doesn't take the receiver's time if it's less certain than this
constexpr float kMaxTimeUncertaintyMs = 15;

// Channels -7 to 6 are 1 to 14. The published header has it as 7, against its
// own range; stock takes off 8.
constexpr uint8_t kGlonassChannelOffset = 8;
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

uint64_t SignalsOf(SatelliteSystem system) {
    switch (system) {
        case SatelliteSystem::kGps:
            return 0xf;
        case SatelliteSystem::kGlonass:
            return 0x30;
        case SatelliteSystem::kGalileo:
            return 0x1c0;
        case SatelliteSystem::kCompass:
        case SatelliteSystem::kBeidou:
            return 0x81e00;
        case SatelliteSystem::kQzss:
            return 0x1e000;
        case SatelliteSystem::kSbas:
            return 0x20000;
        case SatelliteSystem::kNavic:
            return 0x40000;
        case SatelliteSystem::kUnknown:
            break;
    }
    return 0;
}

// Nothing for a signal that isn't known, so whose frequency isn't either.
// Without the field, or if it's empty, it's the main one.
std::optional<Signal> ToSignal(SatelliteSystem system, uint64_t bits) {
    if (bits == 0) return MainSignal(system);
    if (!std::has_single_bit(bits) || !(bits & SignalsOf(system))) return std::nullopt;
    return static_cast<Signal>(bits);
}

// A list that begins with its length
template <typename T>
std::vector<T> ReadList(const QmiFields& fields, uint8_t type) {
    std::vector<T> list;
    std::optional<QmiReader> reader = fields.Find(type);
    if (!reader) return list;
    uint8_t count = 0;
    reader->Read(&count);
    T value;
    while (list.size() < count && reader->Read(&value)) list.push_back(value);
    return list;
}

std::vector<SatelliteSignal> ReadSignalsUsed(const QmiFields& fields) {
    // Later versions have a longer list, beside the first
    std::vector<uint16_t> ids = ReadList<uint16_t>(fields, 0x36);
    if (ids.empty()) ids = ReadList<uint16_t>(fields, 0x2c);
    std::vector<uint64_t> signals = ReadList<uint64_t>(fields, 0x37);
    signals.resize(ids.size());

    std::vector<SatelliteSignal> used;
    for (size_t i = 0; i < ids.size(); i++) {
        const std::optional<Satellite> satellite = ToSatellite(SystemFromId(ids[i]), ids[i]);
        if (!satellite) continue;
        uint64_t bits = signals[i];
        if (bits == 0) bits = static_cast<uint64_t>(MainSignal(satellite->system));
        for (bits &= SignalsOf(satellite->system); bits != 0; bits &= bits - 1) {
            used.push_back({*satellite, static_cast<Signal>(bits & -bits)});
        }
    }
    return used;
}

std::optional<int> ToGlonassChannel(uint8_t value) {
    if (value < 1 || value > 14) return std::nullopt;
    return value - kGlonassChannelOffset;
}

int64_t MsToNs(double ms) {
    return std::llround(ms * 1e6);
}

std::optional<SignalMeasurement> ReadMeasurement(SatelliteSystem system, Signal signal,
                                                 QmiReader* reader, bool* ok) {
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
    m.source.signal = signal;
    if (system == SatelliteSystem::kGlonass) m.glonass_channel = ToGlonassChannel(glonass_channel);
    if (std::optional<Satellite> satellite = ToSatellite(system, id)) {
        m.source.satellite = *satellite;
    } else if (id == kGlonassUnknown && m.glonass_channel) {
        // Android's ID for a GLONASS satellite of which only the channel is known
        m.source.satellite = {system, 100 + *m.glonass_channel};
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
    if (!clock->gps_time_ms &&
        fields.Get(0x18, &system, &week, &week_ms, &bias_ms, &uncertainty_ms) &&
        system == SatelliteSystem::kGps && week != kWeekUnknown && std::isfinite(bias_ms) &&
        uncertainty_ms <= kMaxTimeUncertaintyMs) {
        clock->gps_time_ms = week * kMsPerWeek + week_ms;
        clock->bias_ms = bias_ms;
        clock->bias_uncertainty_ms = uncertainty_ms;
    }
    if (auto counter_ms = fields.Get<uint32_t>(0x1a)) clock->counter_ms = *counter_ms;
}

void DecodeDelays(const QmiFields& fields, SignalDelays* delays) {
    enum Valid : uint8_t { kValidDelay = 0x1, kValidUncertainty = 0x2 };
    const auto read = [&fields](uint8_t type, SignalDelay* delay) {
        uint8_t valid;
        float ms, uncertainty_ms;
        // Each message may have its own ones only
        if (!fields.Get(type, &valid, &ms, &uncertainty_ms)) return;
        if ((valid & kValidDelay) && std::isfinite(ms)) delay->ms = ms;
        if ((valid & kValidUncertainty) && std::isfinite(uncertainty_ms)) {
            delay->uncertainty_ms = uncertainty_ms;
        }
    };
    read(0x12, &delays->gps_glonass);
    read(0x13, &delays->gps_beidou);
    read(0x14, &delays->gps_galileo);
    read(0x21, &delays->gps_l1_l5);
    read(0x23, &delays->beidou_b1i_b2a);
    read(0x24, &delays->beidou_b1i_b1c);
    read(0x25, &delays->galileo_e1_e5a);
    read(0x2a, &delays->gps_navic);
}

std::optional<float> DecodeGain(const QmiFields& fields) {
    constexpr int32_t kInvalid = INT32_MAX;
    constexpr float kStepsPerDb = 100;
    // A second figure follows, for the noise in the band
    const std::optional<int32_t> gain = fields.Get<int32_t>(0x1f);
    if (!gain || *gain == kInvalid) return std::nullopt;
    return *gain / kStepsPerDb;
}

template <typename T>
std::optional<T> Finite(std::optional<T> value) {
    return value && std::isfinite(*value) ? value : std::nullopt;
}

// A value whose message says separately if it's valid
template <typename T>
std::optional<T> FiniteIf(bool valid, T value) {
    return valid && std::isfinite(value) ? std::optional(value) : std::nullopt;
}

}  // namespace

Signal MainSignal(SatelliteSystem system) {
    switch (system) {
        case SatelliteSystem::kGps:
        case SatelliteSystem::kUnknown:
            break;
        case SatelliteSystem::kGlonass:
            return Signal::kGlonassG1;
        case SatelliteSystem::kGalileo:
            return Signal::kGalileoE1;
        case SatelliteSystem::kCompass:
        case SatelliteSystem::kBeidou:
            return Signal::kBeidouB1i;
        case SatelliteSystem::kQzss:
            return Signal::kQzssL1Ca;
        case SatelliteSystem::kSbas:
            return Signal::kSbasL1;
        case SatelliteSystem::kNavic:
            return Signal::kNavicL5;
    }
    return Signal::kGpsL1Ca;
}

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
        case LocStatus::kGnssDisabled:
            return "GNSS disabled";
        case LocStatus::kRejected:
            return "rejected";
        case LocStatus::kNoAnswer:
            return "no answer";
        case LocStatus::kDisconnected:
            return "the location service went away";
        case LocStatus::kGeofenceExists:
            return "geofence exists";
        case LocStatus::kUnknownGeofence:
            return "unknown geofence";
    }
    return "unknown status";
}

bool SatelliteBlocklist::Add(const Satellite& satellite) {
    uint64_t* mask = nullptr;
    int first_id = 1;
    switch (satellite.system) {
        case SatelliteSystem::kGlonass:
            mask = &glonass;
            break;
        case SatelliteSystem::kCompass:
        case SatelliteSystem::kBeidou:
            mask = &beidou;
            break;
        case SatelliteSystem::kQzss:
            mask = &qzss;
            first_id = 193;
            break;
        case SatelliteSystem::kGalileo:
            mask = &galileo;
            break;
        case SatelliteSystem::kSbas:
            mask = &sbas;
            first_id = 120;
            break;
        case SatelliteSystem::kNavic:
            mask = &navic;
            break;
        case SatelliteSystem::kGps:
        case SatelliteSystem::kUnknown:
            return false;
    }
    if (satellite.id == 0) {
        *mask = ~uint64_t{0};
        return true;
    }
    const std::optional<Satellite> known = ToSatellite(satellite.system, satellite.id);
    if (!known) return false;
    *mask |= uint64_t{1} << (known->id - first_id);
    return true;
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

    report.signals_used = ReadSignalsUsed(fields);
    return report;
}

std::vector<SatelliteInfo> DecodeSatelliteReport(const QmiFields& fields) {
    std::vector<SatelliteInfo> satellites;
    // Later versions have a longer list, beside the first, in which each of a
    // satellite's signals has an entry
    std::optional<QmiReader> reader = fields.Find(0x11);
    const bool has_channels = reader.has_value();
    if (!reader) reader = fields.Find(0x10);
    if (!reader) return satellites;
    const std::vector<uint64_t> signals = ReadList<uint64_t>(fields, 0x12);

    uint8_t count = 0;
    reader->Read(&count);
    for (size_t i = 0; i < count; i++) {
        uint32_t valid, tracking;
        SatelliteSystem system;
        uint16_t id;
        uint8_t health, data_mask, glonass_channel = 0;
        float elevation, azimuth, snr;
        if (!reader->Read(&valid, &system, &id, &health, &tracking, &data_mask, &elevation,
                          &azimuth, &snr) ||
            (has_channels && !reader->Read(&glonass_channel))) {
            break;
        }
        if (!(valid & kValidSystem) || !(valid & kValidId)) continue;
        std::optional<Satellite> satellite = ToSatellite(system, id);
        const std::optional<Signal> signal = ToSignal(system, i < signals.size() ? signals[i] : 0);
        if (!satellite || !signal) continue;

        SatelliteInfo info;
        info.source = {*satellite, *signal};
        if (satellite->system == SatelliteSystem::kGlonass) {
            info.glonass_channel = ToGlonassChannel(glonass_channel);
        }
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

std::optional<SatelliteOrbit> DecodeSatelliteOrbit(const QmiFields& fields) {
    enum Flags : uint16_t { kPredicted = 0x1 };
    SatelliteOrbit orbit;

    const auto id = fields.Get<uint16_t>(0x01);
    const auto time_s = fields.Get<double>(0x02);
    if (!id || !time_s || !std::isfinite(*time_s)) return std::nullopt;
    const auto satellite = ToSatellite(SystemFromId(*id), *id);
    if (!satellite) return std::nullopt;
    orbit.satellite = *satellite;
    orbit.reference_time_s = *time_s;

    // The constant terms are apart from the others
    std::optional<QmiReader> constants = fields.Find(0x10);
    std::optional<QmiReader> others = fields.Find(0x11);
    std::optional<QmiReader> clock = fields.Find(0x12);
    if (!constants || !others || !clock) return std::nullopt;
    for (auto& [c0, c1, c2, c3] : orbit.position_m) {
        if (!constants->Read(&c0) || !others->Read(&c1, &c2, &c3)) return std::nullopt;
        if (!std::isfinite(c0 + c1 + c2 + c3)) return std::nullopt;
    }
    for (double& term : orbit.clock_bias_ms) {
        float value;
        if (!clock->Read(&value) || !std::isfinite(value)) return std::nullopt;
        term = value;
    }
    const auto uncertainty = Finite(fields.Get<float>(0x16));
    if (!uncertainty || *uncertainty <= 0) return std::nullopt;
    orbit.uncertainty_m = *uncertainty;

    orbit.ionosphere_m = Finite(fields.Get<float>(0x17));
    orbit.ionosphere_mps = Finite(fields.Get<float>(0x18)).value_or(0);
    orbit.troposphere_m = Finite(fields.Get<float>(0x1b));
    orbit.issue_of_data = fields.Get<uint16_t>(0x14);

    const uint16_t known = fields.Get<uint16_t>(0x03).value_or(0);
    const uint16_t flags = fields.Get<uint16_t>(0x04).value_or(0);
    if (known & kPredicted) {
        orbit.source = flags & kPredicted ? SatelliteOrbit::Source::kPredicted
                                          : SatelliteOrbit::Source::kSatellite;
    }
    return orbit;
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

std::optional<bool> DecodeGeofenceAlert(const QmiFields& fields) {
    const std::optional<uint32_t> alert = fields.Get<uint32_t>(0x01);
    if (alert == kAlertGnssUnavailable) return false;
    if (alert == kAlertGnssAvailable) return true;
    return std::nullopt;
}

std::optional<GeofenceBreach> DecodeGeofenceBreach(const QmiFields& fields) {
    GeofenceBreach breach;
    uint32_t type;
    if (!fields.Get(0x01, &breach.modem_id) || !fields.Get(0x02, &type) ||
        (type != kBreachEntering && type != kBreachLeaving)) {
        return std::nullopt;
    }
    breach.entered = type == kBreachEntering;

    uint64_t utc_ms;
    double latitude, longitude;
    float semi_minor, semi_major, azimuth, speed, altitude, vertical_uncertainty, vertical_speed;
    float heading;
    uint8_t has_speed, has_altitude, has_vertical_uncertainty, has_vertical_speed, has_heading;
    if (fields.Get(0x10, &utc_ms, &latitude, &longitude, &semi_minor, &semi_major, &azimuth,
                   &has_speed, &speed, &has_altitude, &altitude, &has_vertical_uncertainty,
                   &vertical_uncertainty, &has_vertical_speed, &vertical_speed, &has_heading,
                   &heading)) {
        PositionReport& position = breach.position;
        position.success = true;
        position.utc_ms = utc_ms;
        position.latitude = Finite<double>(latitude);
        position.longitude = Finite<double>(longitude);
        position.horizontal_uncertainty_m = Finite<float>(std::hypot(semi_minor, semi_major));
        position.speed_mps = FiniteIf(has_speed, speed);
        position.altitude_m = FiniteIf(has_altitude, altitude);
        position.vertical_uncertainty_m = FiniteIf(has_vertical_uncertainty, vertical_uncertainty);
        position.heading_deg = FiniteIf(has_heading, heading);
    }
    return breach;
}

std::optional<uint32_t> DecodeAddGeofence(const QmiFields& fields) {
    return fields.Get<uint32_t>(0x11);
}

std::optional<bool> DecodeGetSecondBand(const QmiFields& fields) {
    const std::optional<uint64_t> systems = fields.Get<uint64_t>(0x10);
    if (!systems) return std::nullopt;
    return (*systems & kAllSystems) == kAllSystems;
}

std::optional<double> DecodeGetEnergy(const QmiFields& fields) {
    constexpr uint64_t kInvalid = UINT64_MAX;
    constexpr double kUnitMj = 0.1;
    const std::optional<uint64_t> energy = fields.Get<uint64_t>(0x02);
    if (!energy || *energy == kInvalid) return std::nullopt;
    return *energy * kUnitMj;
}

uint32_t DecodeGetBatchSize(const QmiFields& fields) {
    return fields.Get<uint32_t>(0x03).value_or(0);
}

std::vector<PositionReport> DecodeReadBatch(const QmiFields& fields) {
    std::vector<PositionReport> positions;
    std::optional<QmiReader> reader = fields.Find(0x11);
    if (!reader) return positions;

    uint8_t count = 0;
    reader->Read(&count);
    for (int i = 0; i < count; i++) {
        uint32_t fix_id, technology, week_ms;
        uint64_t valid, utc_ms;
        double latitude, longitude;
        float horizontal_uncertainty, speed, speed_uncertainty, altitude, vertical_speed, heading;
        float heading_uncertainty, time_uncertainty, magnetic_deviation, vertical_uncertainty;
        uint8_t confidence;
        uint16_t week;
        if (!reader->Read(&fix_id, &valid, &latitude, &longitude, &horizontal_uncertainty, &speed,
                          &speed_uncertainty, &altitude, &vertical_speed, &heading,
                          &heading_uncertainty, &technology, &utc_ms, &time_uncertainty,
                          &magnetic_deviation, &vertical_uncertainty, &confidence, &week,
                          &week_ms)) {
            break;
        }
        PositionReport& position = positions.emplace_back();
        position.success = true;
        position.latitude = FiniteIf(valid & kBatchedLatitude, latitude);
        position.longitude = FiniteIf(valid & kBatchedLongitude, longitude);
        position.horizontal_uncertainty_m =
                FiniteIf(valid & kBatchedHorizontalUncertainty, horizontal_uncertainty);
        position.speed_mps = FiniteIf(valid & kBatchedSpeed, speed);
        position.speed_uncertainty_mps =
                FiniteIf(valid & kBatchedSpeedUncertainty, speed_uncertainty);
        position.altitude_m = FiniteIf(valid & kBatchedAltitude, altitude);
        position.vertical_uncertainty_m =
                FiniteIf(valid & kBatchedVerticalUncertainty, vertical_uncertainty);
        position.heading_deg = FiniteIf(valid & kBatchedHeading, heading);
        position.heading_uncertainty_deg =
                FiniteIf(valid & kBatchedHeadingUncertainty, heading_uncertainty);
        if (valid & kBatchedUtc) position.utc_ms = utc_ms;
    }
    return positions;
}

std::optional<MeasurementReport> MeasurementAssembler::Add(const QmiFields& fields) {
    const std::optional<uint8_t> part = fields.Get<uint8_t>(0x01);
    const std::optional<uint8_t> parts = fields.Get<uint8_t>(0x02);
    const std::optional<SatelliteSystem> system = fields.Get<SatelliteSystem>(0x03);
    if (!part || !parts || !system) return std::nullopt;

    // With many satellites, a part may itself come in several
    uint8_t subpart = 1, subparts = 1;
    if (!fields.Get(0x36, &subpart) || !fields.Get(0x37, &subparts)) subpart = subparts = 1;

    const std::optional<uint32_t> counter_ms = fields.Get<uint32_t>(0x1a);
    if (*part == 1 && subpart <= 1) {
        report_.emplace();
    } else if (report_ && counter_ms && report_->clock.counter_ms &&
               counter_ms != report_->clock.counter_ms) {
        // Another epoch, whose start got lost
        report_.reset();
    }
    if (!report_) return std::nullopt;

    DecodeClock(fields, &report_->clock);
    DecodeDelays(fields, &report_->delays);
    // Each message is about one signal
    if (auto signal = ToSignal(*system, fields.Get<uint64_t>(0x1e).value_or(0))) {
        // The subparts repeat it
        if (auto gain = DecodeGain(fields); gain && subpart <= 1) {
            report_->gains.push_back({*system, *signal, *gain});
        }
        // The second list is for what the first has no room for
        for (const uint8_t list : {0x1b, 0x2e}) {
            std::optional<QmiReader> reader = fields.Find(list);
            if (!reader) continue;
            uint8_t count = 0;
            reader->Read(&count);
            bool ok = true;
            for (int i = 0; i < count && ok && report_->measurements.size() < kMaxMeasurements;
                 i++) {
                if (auto measurement = ReadMeasurement(*system, *signal, &*reader, &ok)) {
                    report_->measurements.push_back(*measurement);
                }
            }
        }
    }
    if (*part < *parts || subpart < subparts) return std::nullopt;
    return std::exchange(report_, std::nullopt);
}

std::vector<uint8_t> EncodeRegisterEvents(uint64_t events) {
    return QmiFieldsWriter().Put(0x01, events).data();
}

std::vector<uint8_t> EncodeStart(const SessionConfig& config) {
    PowerMode power = config.power;
    if (power == PowerMode::kLow && config.interval_ms > kMaxLowPowerIntervalMs) {
        power = PowerMode::kNormal;
    }
    // Only the low power mode has one
    const uint32_t between_measurements_ms = power == PowerMode::kLow ? config.interval_ms : 0;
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
            .Put(0x1a, power, between_measurements_ms)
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
    return QmiFieldsWriter().Put(0x10, kAllSystems).Put(0x11, kAllSystems).data();
}

std::vector<uint8_t> EncodeEnableSecondBand() {
    return QmiFieldsWriter().Put(0x10, kAllSystems).data();
}

std::vector<uint8_t> EncodeSetBlocklist(const SatelliteBlocklist& blocklist) {
    QmiFieldsWriter fields;
    uint8_t type = 0x10;
    for (const uint64_t mask : {blocklist.glonass, blocklist.beidou, blocklist.qzss,
                                blocklist.galileo, blocklist.sbas, blocklist.navic}) {
        // Those to add to the engine's list, and those to take off it
        fields.Put(type, mask).Put(type + 1, ~mask);
        type += 2;
    }
    return fields.data();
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

std::vector<uint8_t> EncodeAddGeofence(const GeofenceConfig& config) {
    constexpr uint8_t kWithPosition = 1;
    return QmiFieldsWriter()
            .Put(0x01, kTransactionId)
            .Put(0x02, config.latitude, config.longitude, config.radius_m)
            .Put(0x03, kReportEnteringAndLeaving)
            .Put(0x04, kWithPosition)
            .Put(0x12, config.responsiveness_s)
            .data();
}

std::vector<uint8_t> EncodeDeleteGeofence(uint32_t modem_id) {
    return QmiFieldsWriter().Put(0x01, modem_id).Put(0x02, kTransactionId).data();
}

std::vector<uint8_t> EncodePauseGeofence(uint32_t modem_id, bool pause) {
    return QmiFieldsWriter()
            .Put(0x01, modem_id)
            .Put(0x02, kTransactionId)
            .Put(0x10, pause ? kGeofenceSuspended : kGeofenceActive)
            .data();
}

std::vector<uint8_t> EncodeGetBatchSize(uint32_t positions) {
    return QmiFieldsWriter().Put(0x01, kTransactionId).Put(0x02, positions).data();
}

std::vector<uint8_t> EncodeStartBatching(const BatchingConfig& config) {
    QmiFieldsWriter fields;
    // The accuracy is stock's
    fields.Put(0x10, config.interval_ms).Put(0x11, kAccuracyMedium);
    if (config.min_distance_m != 0) fields.Put(0x13, config.min_distance_m);
    return fields.data();
}

std::vector<uint8_t> EncodeStopBatching() {
    return QmiFieldsWriter().Put(0x01, kTransactionId).data();
}

std::vector<uint8_t> EncodeReadBatch(uint32_t positions) {
    return QmiFieldsWriter().Put(0x01, positions).Put(0x02, kTransactionId).data();
}

std::vector<uint8_t> EncodeReleaseBatch() {
    return QmiFieldsWriter().Put(0x01, kTransactionId).data();
}

std::vector<uint8_t> EncodeDeleteAllAssistance() {
    return QmiFieldsWriter().Put(0x01, uint8_t{1}).data();
}

std::vector<uint8_t> EncodeDeleteAssistance(uint32_t data) {
    // The bits for GPS, GLONASS, SBAS, BeiDou and Galileo, where there's one for each
    static constexpr struct {
        AssistanceData data;
        uint64_t bits;
    } kDataBits[] = {
            {kAssistPosition, 0x400},
            {kAssistTime, 0x800},
            {kAssistIonosphere, 0x1000},
            {kAssistUtc, 0x2000},
            {kAssistHealth, 0x4000},
            {kAssistSatelliteDirections, 0x1 | 0x10 | 0x100 | 0x80000 | 0x8000000},
            {kAssistSatelliteSteering, 0x2 | 0x20 | 0x200 | 0x100000 | 0x10000000},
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
        QmiWriter beidou;
        beidou.Write(uint8_t{37});
        for (uint16_t id = 201; id <= 237; id++) beidou.Write(id, orbits);
        QmiWriter galileo;
        galileo.Write(uint8_t{36});
        for (uint16_t id = 301; id <= 336; id++) galileo.Write(id, orbits);
        fields.Put(0x14, beidou).Put(0x15, galileo);
    }
    return fields.data();
}

}  // namespace gts6lwifi::gnss
