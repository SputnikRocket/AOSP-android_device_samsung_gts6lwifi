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

/*
 * The messages of the modem's location service (QMI service 16, "LOC"), which
 * runs its GNSS engine. Only the ones the HAL uses, and only their fields
 * that it uses.
 *
 * Their layout is that of Qualcomm's location_service_v02.h, in the copies
 * that AOSP published for the Nexus 5X (device/lge/bullhead) and that Code
 * Aurora published with Android 9 (vendor/qcom/opensource/location). What came
 * after those is from the tables that stock's own libloc_api_v02 encodes and
 * decodes its messages by (version 2.0x81), and from what it does with them.
 * Newer versions add fields to the messages, under types of their own, and
 * keep the older ones.
 *
 * The service answers each request with a response, which only says if it took
 * it. Most requests then get an indication with the same message ID, with how
 * it went.
 */

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "QmiMessage.h"

namespace gts6lwifi::gnss {

constexpr uint32_t kLocService = 16;

enum LocMessage : uint16_t {
    kLocRegisterEvents = 0x0021,
    kLocStart = 0x0022,
    kLocStop = 0x0023,
    kLocPositionReport = 0x0024,
    kLocSatelliteReport = 0x0025,
    kLocNmea = 0x0026,
    kLocTimeRequest = 0x0028,
    kLocOrbitsRequest = 0x0029,
    kLocPositionRequest = 0x002a,
    kLocInjectOrbits = 0x0035,
    kLocInjectTime = 0x0038,
    kLocInjectPosition = 0x0039,
    kLocSetEngineLock = 0x003a,
    kLocSetNmeaTypes = 0x003e,
    kLocDeleteAssistance = 0x0044,
    kLocSetOperationMode = 0x004a,
    kLocGeofenceAlert = 0x0061,
    kLocGeofenceBreach = 0x0062,
    kLocAddGeofence = 0x0063,
    kLocDeleteGeofence = 0x0064,
    kLocEditGeofence = 0x0066,
    kLocGetBatchSize = 0x0075,
    kLocStartBatching = 0x0076,
    kLocBatchFull = 0x0077,
    kLocReadBatch = 0x0079,
    kLocStopBatching = 0x007a,
    kLocReleaseBatch = 0x007b,
    kLocMeasurementReport = 0x0086,
    kLocSatelliteOrbit = 0x0087,
    kLocSetMeasurementSystems = 0x0088,
    kLocInjectXtra = 0x00a7,
    kLocSetBlocklist = 0x00b6,
    kLocGetEnergy = 0x00cc,
    kLocSetSecondBand = 0x00e0,
    kLocGetSecondBand = 0x00e1,
};

// What the service sends without being asked, to those who registered for it
enum LocEvent : uint64_t {
    kEventPosition = 0x1,
    kEventSatellites = 0x2,
    kEventNmea = 0x4,
    kEventTimeRequest = 0x10,
    kEventOrbitsRequest = 0x20,
    kEventPositionRequest = 0x40,
    kEventGeofenceAlert = 0x8000,
    kEventGeofenceBreach = 0x10000,
    kEventBatchFull = 0x80000,
    kEventMeasurements = 0x1000000,
    kEventSatelliteOrbits = 0x2000000,
};

// How a request went: the service's own values, and ours above them
enum class LocStatus : uint32_t {
    kSuccess = 0,
    kGeneralFailure = 1,
    kUnsupported = 2,
    kInvalidParameter = 3,
    kEngineBusy = 4,
    kPhoneOffline = 5,
    kTimeout = 6,
    kConfigNotSupported = 7,
    kInsufficientMemory = 8,
    kMaxGeofences = 9,
    kXtraVersionCheckFailed = 10,
    kGnssDisabled = 11,

    kRejected = 0x10000,  // the service didn't take the request
    kNoAnswer,
    kDisconnected,
    kGeofenceExists,
    kUnknownGeofence,
};

const char* ToString(LocStatus status);

// Whose requests for positions the engine refuses
enum class LocLock : uint32_t {
    kNone = 1,
    kNetwork = 3,  // those that come in over the mobile network
    kAll = 4,
};

enum class PowerMode : uint32_t {
    kFullTracking = 1,  // the receiver stays on between measurements
    kNormal = 2,
    kLow = 4,  // for the background
};

struct SessionConfig {
    bool single = false;
    uint32_t interval_ms = 1000;
    uint32_t accuracy_m = 0;
    PowerMode power = PowerMode::kNormal;

    bool operator==(const SessionConfig&) const = default;
};

enum class SatelliteSystem : uint32_t {
    kUnknown = 0,
    kGps = 1,
    kGalileo = 2,
    kSbas = 3,
    kCompass = 4,  // BeiDou's old name
    kGlonass = 5,
    kBeidou = 6,
    kQzss = 7,
    kNavic = 8,  // not in those headers: from Qualcomm's later location HALs
};

// A satellite, with its ID as Android counts it: the service's own ones
// differ between messages
struct Satellite {
    SatelliteSystem system = SatelliteSystem::kUnknown;
    int id = 0;

    bool operator==(const Satellite&) const = default;
};

// The signals that satellites send, as the service has them in its masks
enum class Signal : uint64_t {
    kGpsL1Ca = 0x1,
    kGpsL1C = 0x2,
    kGpsL2C = 0x4,
    kGpsL5 = 0x8,
    kGlonassG1 = 0x10,
    kGlonassG2 = 0x20,
    kGalileoE1 = 0x40,
    kGalileoE5a = 0x80,
    kGalileoE5b = 0x100,
    kBeidouB1i = 0x200,
    kBeidouB1c = 0x400,
    kBeidouB2i = 0x800,
    kBeidouB2aData = 0x1000,
    kQzssL1Ca = 0x2000,
    kQzssL1s = 0x4000,
    kQzssL2C = 0x8000,
    kQzssL5 = 0x10000,
    kSbasL1 = 0x20000,
    kNavicL5 = 0x40000,
    kBeidouB2aPilot = 0x80000,
};

// The one that receivers for a single band take
Signal MainSignal(SatelliteSystem system);

struct SatelliteSignal {
    Satellite satellite;
    Signal signal = Signal::kGpsL1Ca;

    bool operator==(const SatelliteSignal&) const = default;
};

struct PositionReport {
    bool success = false;
    std::optional<double> latitude;
    std::optional<double> longitude;
    std::optional<float> horizontal_uncertainty_m;
    std::optional<float> altitude_m;  // above the WGS 84 ellipsoid
    std::optional<float> vertical_uncertainty_m;
    std::optional<float> speed_mps;
    std::optional<float> speed_uncertainty_mps;
    std::optional<float> heading_deg;
    std::optional<float> heading_uncertainty_deg;
    std::optional<uint64_t> utc_ms;
    std::vector<SatelliteSignal> signals_used;
};

// Of one signal: a satellite may be there more than once
struct SatelliteInfo {
    SatelliteSignal source;
    std::optional<int> glonass_channel;
    bool healthy = false;
    bool health_known = false;
    bool has_ephemeris = false;
    bool has_almanac = false;
    float elevation_deg = 0;
    float azimuth_deg = 0;
    float cn0_dbhz = 0;  // in the baseband, after the losses on the way there
};

// What was measured of a satellite's signal
struct SignalMeasurement {
    enum class TimeState {
        kNone,
        kCodeLock,  // the time within a millisecond
        kBitSync,   // within a bit
        kFull,      // within a week (a day for GLONASS)
    };

    SatelliteSignal source;
    std::optional<int> glonass_channel;
    float cn0_dbhz = 0;  // in the baseband
    TimeState time_state = TimeState::kNone;
    // When the satellite sent the signal, as far as time_state goes
    int64_t satellite_time_ns = 0;
    int64_t satellite_time_uncertainty_ns = 0;
    float range_rate_mps = 0;
    float range_rate_uncertainty_mps = 0;
    // While the carrier is tracked
    std::optional<double> carrier_phase_cycles;
    // Counts the times that the phase lost whole cycles
    std::optional<uint8_t> cycle_slips;
};

// The receiver's clock when the measurements were made
struct ReceiverClock {
    // The receiver's own count of milliseconds
    std::optional<uint32_t> counter_ms;
    // GPS time: the milliseconds since its epoch, minus the bias
    std::optional<int64_t> gps_time_ms;
    float bias_ms = 0;
    float bias_uncertainty_ms = 0;
    std::optional<int> leap_seconds;
    std::optional<float> drift_mps;
    float drift_uncertainty_mps = 0;
};

// How much later one signal is measured than another that left at the same time
struct SignalDelay {
    std::optional<float> ms;
    std::optional<float> uncertainty_ms;
};

// Between the main signals of two systems, or between a system's two bands.
// The first one's time minus the second's.
struct SignalDelays {
    SignalDelay gps_glonass;
    SignalDelay gps_beidou;
    SignalDelay gps_galileo;
    SignalDelay gps_navic;
    SignalDelay gps_l1_l5;
    SignalDelay galileo_e1_e5a;
    SignalDelay beidou_b1i_b1c;
    SignalDelay beidou_b1i_b2a;
};

// How much the receiver amplifies the band of a signal: less, the more noise
// there is
struct ReceiverGain {
    SatelliteSystem system = SatelliteSystem::kUnknown;
    Signal signal = Signal::kGpsL1Ca;
    float db = 0;
};

struct MeasurementReport {
    ReceiverClock clock;
    bool full_tracking = false;
    std::vector<SignalMeasurement> measurements;
    SignalDelays delays;
    std::vector<ReceiverGain> gains;
};

// Where a satellite is around a time, in WGS 84's earth-fixed coordinates, and
// what its clock is off by
struct SatelliteOrbit {
    enum class Source {
        kUnknown,
        kSatellite,
        kPredicted,  // XTRA
    };
    using Polynomial = std::array<double, 4>;

    Satellite satellite;
    // In the system's own time. Which day or week it's in differs between
    // systems, so it's only good within those.
    double reference_time_s = 0;
    // Of the seconds since then
    std::array<Polynomial, 3> position_m = {};
    Polynomial clock_bias_ms = {};
    float uncertainty_m = 0;
    // On the way from there to here, and how they change
    std::optional<float> ionosphere_m;
    float ionosphere_mps = 0;
    std::optional<float> troposphere_m;
    std::optional<uint16_t> issue_of_data;
    Source source = Source::kUnknown;
};

struct GeofenceConfig {
    double latitude = 0;
    double longitude = 0;
    uint32_t radius_m = 0;
    // How long after a breach the modem may take to notice it
    uint32_t responsiveness_s = 0;
};

// Which breaches to report
struct GeofenceBreaches {
    bool entering = false;
    bool leaving = false;
};

struct GeofenceBreach {
    uint32_t modem_id = 0;
    bool entered = false;  // or else, left
    PositionReport position;
};

struct BatchingConfig {
    uint32_t interval_ms = 0;
    uint32_t min_distance_m = 0;
    // Or else, the oldest positions make room for new ones
    bool wake_when_full = false;

    bool operator==(const BatchingConfig&) const = default;
};

// Satellites that the engine does without, as the service has them: a mask for
// each system. There's none for GPS, whose satellites it always takes.
struct SatelliteBlocklist {
    uint64_t glonass = 0;
    uint64_t beidou = 0;
    uint64_t qzss = 0;
    uint64_t galileo = 0;
    uint64_t sbas = 0;
    uint64_t navic = 0;

    // ID 0 is for all of the system's. False if the engine can't do without
    // it.
    bool Add(const Satellite& satellite);

    bool operator==(const SatelliteBlocklist&) const = default;
};

struct OrbitLimits {
    uint32_t max_file_size = 0;
    uint32_t max_part_size = 0;
};

// The measurements of an epoch come in several messages, one or more for each
// signal. This puts them together.
class MeasurementAssembler {
  public:
    // The whole epoch's, once its last message is here
    std::optional<MeasurementReport> Add(const QmiFields& fields);

  private:
    std::optional<MeasurementReport> report_;
};

// Received messages
// Nothing if the service took the request, or else QMI's own error code
std::optional<uint16_t> DecodeResponseError(const QmiFields& fields);
LocStatus DecodeStatus(const QmiFields& fields);
PositionReport DecodePositionReport(const QmiFields& fields);
std::vector<SatelliteInfo> DecodeSatelliteReport(const QmiFields& fields);
// Nothing if it lacks something that a position needs
std::optional<SatelliteOrbit> DecodeSatelliteOrbit(const QmiFields& fields);
std::string DecodeNmea(const QmiFields& fields);
std::optional<OrbitLimits> DecodeOrbitsRequest(const QmiFields& fields);
// Whether geofences are watched. Nothing if the alert is about something else.
std::optional<bool> DecodeGeofenceAlert(const QmiFields& fields);
std::optional<GeofenceBreach> DecodeGeofenceBreach(const QmiFields& fields);
// The answers to these requests
std::optional<uint32_t> DecodeAddGeofence(const QmiFields& fields);  // the modem's ID for it
// Whether the engine takes the second band, such as L5, of every system
std::optional<bool> DecodeGetSecondBand(const QmiFields& fields);
// What the engine has used since the tablet's first start ever, in millijoules
std::optional<double> DecodeGetEnergy(const QmiFields& fields);
uint32_t DecodeGetBatchSize(const QmiFields& fields);
std::vector<PositionReport> DecodeReadBatch(const QmiFields& fields);

// The fields of requests
std::vector<uint8_t> EncodeRegisterEvents(uint64_t events);
std::vector<uint8_t> EncodeStart(const SessionConfig& config);
std::vector<uint8_t> EncodeStop();
std::vector<uint8_t> EncodeInjectTime(int64_t utc_ms, uint32_t uncertainty_ms);
std::vector<uint8_t> EncodeInjectPosition(double latitude, double longitude, float accuracy_m);
std::vector<uint8_t> EncodeSetEngineLock(LocLock lock);
std::vector<uint8_t> EncodeSetNmeaTypes();
std::vector<uint8_t> EncodeSetStandaloneMode();
// Those to report measurements and orbits of
std::vector<uint8_t> EncodeSetMeasurementSystems();
// Of every system
std::vector<uint8_t> EncodeEnableSecondBand();
// In place of the one before
std::vector<uint8_t> EncodeSetBlocklist(const SatelliteBlocklist& blocklist);
// Both kLocInjectOrbits' and kLocInjectXtra's. Parts count from 1.
std::vector<uint8_t> EncodeInjectOrbitsPart(LocMessage message, uint32_t total_size, uint16_t parts,
                                            uint16_t part, std::span<const uint8_t> data);
// It reports both entering and leaving, with the position
std::vector<uint8_t> EncodeAddGeofence(const GeofenceConfig& config);
std::vector<uint8_t> EncodeDeleteGeofence(uint32_t modem_id);
std::vector<uint8_t> EncodePauseGeofence(uint32_t modem_id, bool pause);
// Reserves room for that many positions, or as many as the modem can
std::vector<uint8_t> EncodeGetBatchSize(uint32_t positions);
std::vector<uint8_t> EncodeStartBatching(const BatchingConfig& config);
std::vector<uint8_t> EncodeStopBatching();
// The most positions that one kLocReadBatch gets
constexpr uint32_t kMaxBatchRead = 5;
std::vector<uint8_t> EncodeReadBatch(uint32_t positions);
std::vector<uint8_t> EncodeReleaseBatch();

enum AssistanceData : uint32_t {
    kAssistEphemeris = 1 << 0,
    kAssistAlmanac = 1 << 1,
    kAssistPosition = 1 << 2,
    kAssistTime = 1 << 3,
    kAssistIonosphere = 1 << 4,
    kAssistUtc = 1 << 5,
    kAssistHealth = 1 << 6,
    kAssistSatelliteDirections = 1 << 7,
    kAssistSatelliteSteering = 1 << 8,
    kAssistSensitivity = 1 << 9,
    kAssistIntegrity = 1 << 10,
    kAssistCells = 1 << 11,
};
std::vector<uint8_t> EncodeDeleteAllAssistance();
std::vector<uint8_t> EncodeDeleteAssistance(uint32_t data);

}  // namespace gts6lwifi::gnss
