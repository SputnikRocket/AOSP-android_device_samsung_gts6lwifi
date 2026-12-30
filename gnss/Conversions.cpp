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

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <utility>

namespace gts6lwifi::gnss {

using aidl::android::hardware::gnss::ElapsedRealtime;
using aidl::android::hardware::gnss::GnssClock;
using aidl::android::hardware::gnss::GnssConstellationType;
using aidl::android::hardware::gnss::GnssData;
using aidl::android::hardware::gnss::GnssLocation;
using aidl::android::hardware::gnss::GnssMeasurement;
using aidl::android::hardware::gnss::GnssSignalType;
using aidl::android::hardware::gnss::IGnss;
using aidl::android::hardware::gnss::IGnssCallback;
using aidl::android::hardware::gnss::SatellitePvt;

namespace {

// Systems share these bands, under names of their own
constexpr double kL1Hz = 1575.42e6;
constexpr double kL2Hz = 1227.6e6;
constexpr double kL5Hz = 1176.45e6;
constexpr double kE5bHz = 1207.14e6;
constexpr double kBeidouB1iHz = 1561.098e6;
constexpr double kGlonassG1Hz = 1602e6;
constexpr double kGlonassG1ChannelHz = 562.5e3;
constexpr double kGlonassG2Hz = 1246e6;
constexpr double kGlonassG2ChannelHz = 437.5e3;

// What stock adds to the engine's figure, on this model, for the strength at
// the antenna
constexpr float kAntennaLossDb = 5;

constexpr double kLightSpeedMps = 299792458;
constexpr double kNsPerMs = 1e6;

float ToAntennaCn0(float baseband_dbhz) {
    return baseband_dbhz > 0 ? baseband_dbhz + kAntennaLossDb : 0;
}

int32_t ToMeasurementState(const SatelliteSignal& source, SignalMeasurement::TimeState state) {
    const bool glonass = source.satellite.system == SatelliteSystem::kGlonass;
    const bool galileo_e1 = source.signal == Signal::kGalileoE1;
    const bool has_second_code =
            source.signal == Signal::kGpsL5 || source.signal == Signal::kGalileoE5a;
    int32_t bits = GnssMeasurement::STATE_UNKNOWN;
    switch (state) {
        case SignalMeasurement::TimeState::kFull:
            if (glonass) {
                bits |= GnssMeasurement::STATE_GLO_TOD_DECODED |
                        GnssMeasurement::STATE_GLO_STRING_SYNC;
            } else {
                bits |= GnssMeasurement::STATE_TOW_DECODED | GnssMeasurement::STATE_SUBFRAME_SYNC;
            }
            if (galileo_e1) bits |= GnssMeasurement::STATE_GAL_E1B_PAGE_SYNC;
            [[fallthrough]];
        case SignalMeasurement::TimeState::kBitSync:
            bits |= GnssMeasurement::STATE_BIT_SYNC;
            if (has_second_code) bits |= GnssMeasurement::STATE_2ND_CODE_LOCK;
            [[fallthrough]];
        case SignalMeasurement::TimeState::kCodeLock:
            bits |= GnssMeasurement::STATE_CODE_LOCK;
            if (galileo_e1) bits |= GnssMeasurement::STATE_GAL_E1BC_CODE_LOCK;
            [[fallthrough]];
        case SignalMeasurement::TimeState::kNone:
            break;
    }
    return bits;
}

// From the reference signal, GPS's L1 C/A, to this one. In the same direction
// as stock's: how far this signal's time is ahead of the reference's.
SignalDelay ToInterSignalBias(Signal signal, const SignalDelays& delays) {
    const auto negate = [](const SignalDelay& delay) {
        return SignalDelay{delay.ms ? std::optional(-*delay.ms) : std::nullopt,
                           delay.uncertainty_ms};
    };
    // By way of the system's main signal
    const auto negate_sum = [](const SignalDelay& a, const SignalDelay& b) {
        SignalDelay sum;
        if (a.ms && b.ms) sum.ms = -(*a.ms + *b.ms);
        if (a.uncertainty_ms && b.uncertainty_ms) {
            sum.uncertainty_ms = *a.uncertainty_ms + *b.uncertainty_ms;
        }
        return sum;
    };
    switch (signal) {
        case Signal::kGpsL1Ca:
        // The same clock and band, and so
        case Signal::kQzssL1Ca:
        case Signal::kSbasL1:
            return {0, 0};
        case Signal::kGpsL5:
        case Signal::kQzssL5:
            return negate(delays.gps_l1_l5);
        case Signal::kGlonassG1:
            return negate(delays.gps_glonass);
        case Signal::kGalileoE1:
            return negate(delays.gps_galileo);
        case Signal::kGalileoE5a:
            return negate_sum(delays.gps_galileo, delays.galileo_e1_e5a);
        case Signal::kBeidouB1i:
            return negate(delays.gps_beidou);
        case Signal::kBeidouB1c:
            return negate_sum(delays.gps_beidou, delays.beidou_b1i_b1c);
        case Signal::kBeidouB2aData:
        case Signal::kBeidouB2aPilot:
            return negate_sum(delays.gps_beidou, delays.beidou_b1i_b2a);
        case Signal::kNavicL5:
            return negate(delays.gps_navic);
        case Signal::kGpsL1C:
        case Signal::kGpsL2C:
        case Signal::kGlonassG2:
        case Signal::kGalileoE5b:
        case Signal::kBeidouB2i:
        case Signal::kQzssL1s:
        case Signal::kQzssL2C:
            break;
    }
    return {};
}

void ConvertInterSignalBias(const SignalDelay& bias, GnssMeasurement* to) {
    if (!bias.ms) return;
    to->fullInterSignalBiasNs = *bias.ms * kNsPerMs;
    to->flags |= GnssMeasurement::HAS_FULL_ISB;
    if (!bias.uncertainty_ms) return;
    to->fullInterSignalBiasUncertaintyNs = *bias.uncertainty_ms * kNsPerMs;
    to->flags |= GnssMeasurement::HAS_FULL_ISB_UNCERTAINTY;
}

double Evaluate(const SatelliteOrbit::Polynomial& p, double x) {
    return p[0] + x * (p[1] + x * (p[2] + x * p[3]));
}

double EvaluateDerivative(const SatelliteOrbit::Polynomial& p, double x) {
    return p[1] + x * (2 * p[2] + x * 3 * p[3]);
}

SatellitePvt::SatelliteEphemerisSource ToEphemerisSource(SatelliteOrbit::Source source) {
    switch (source) {
        case SatelliteOrbit::Source::kSatellite:
            return SatellitePvt::SatelliteEphemerisSource::DEMODULATED;
        case SatelliteOrbit::Source::kPredicted:
            return SatellitePvt::SatelliteEphemerisSource::SERVER_LONG_TERM;
        case SatelliteOrbit::Source::kUnknown:
            break;
    }
    return SatellitePvt::SatelliteEphemerisSource::OTHER;
}

GnssMeasurement ToMeasurement(const SignalMeasurement& m) {
    GnssMeasurement measurement;
    measurement.svid = m.source.satellite.id;
    measurement.signalType = ToSignalType(m.source.signal, m.glonass_channel.value_or(0));
    measurement.flags = GnssMeasurement::HAS_CARRIER_FREQUENCY;
    measurement.state = ToMeasurementState(m.source, m.time_state);
    measurement.receivedSvTimeInNs = m.satellite_time_ns;
    measurement.receivedSvTimeUncertaintyInNs = m.satellite_time_uncertainty_ns;
    measurement.antennaCN0DbHz = ToAntennaCn0(m.cn0_dbhz);
    measurement.basebandCN0DbHz = m.cn0_dbhz;
    measurement.pseudorangeRateMps = m.range_rate_mps;
    measurement.pseudorangeRateUncertaintyMps = m.range_rate_uncertainty_mps;
    return measurement;
}

}  // namespace

ElapsedRealtime ToElapsedRealtime(int64_t elapsed_ns) {
    return {.flags = ElapsedRealtime::HAS_TIMESTAMP_NS, .timestampNs = elapsed_ns};
}

GnssConstellationType ToConstellation(SatelliteSystem system) {
    switch (system) {
        case SatelliteSystem::kGps:
            return GnssConstellationType::GPS;
        case SatelliteSystem::kGalileo:
            return GnssConstellationType::GALILEO;
        case SatelliteSystem::kSbas:
            return GnssConstellationType::SBAS;
        case SatelliteSystem::kCompass:
        case SatelliteSystem::kBeidou:
            return GnssConstellationType::BEIDOU;
        case SatelliteSystem::kGlonass:
            return GnssConstellationType::GLONASS;
        case SatelliteSystem::kQzss:
            return GnssConstellationType::QZSS;
        case SatelliteSystem::kNavic:
            return GnssConstellationType::IRNSS;
        case SatelliteSystem::kUnknown:
            break;
    }
    return GnssConstellationType::UNKNOWN;
}

SatelliteSystem ToSystem(GnssConstellationType constellation) {
    switch (constellation) {
        case GnssConstellationType::GPS:
            return SatelliteSystem::kGps;
        case GnssConstellationType::SBAS:
            return SatelliteSystem::kSbas;
        case GnssConstellationType::GLONASS:
            return SatelliteSystem::kGlonass;
        case GnssConstellationType::QZSS:
            return SatelliteSystem::kQzss;
        case GnssConstellationType::BEIDOU:
            return SatelliteSystem::kBeidou;
        case GnssConstellationType::GALILEO:
            return SatelliteSystem::kGalileo;
        case GnssConstellationType::IRNSS:
            return SatelliteSystem::kNavic;
        case GnssConstellationType::UNKNOWN:
            break;
    }
    return SatelliteSystem::kUnknown;
}

GnssSignalType ToSignalType(Signal signal, int glonass_channel) {
    using Type = GnssSignalType;
    const auto type = [](SatelliteSystem system, double frequency_hz, const char* code) {
        return Type{.constellation = ToConstellation(system),
                    .carrierFrequencyHz = frequency_hz,
                    .codeType = code};
    };
    // Of the signals with a pilot, what's tracked is that
    switch (signal) {
        case Signal::kGpsL1Ca:
            return type(SatelliteSystem::kGps, kL1Hz, Type::CODE_TYPE_C);
        case Signal::kGpsL1C:
            return type(SatelliteSystem::kGps, kL1Hz, Type::CODE_TYPE_L);
        case Signal::kGpsL2C:
            return type(SatelliteSystem::kGps, kL2Hz, Type::CODE_TYPE_L);
        case Signal::kGpsL5:
            return type(SatelliteSystem::kGps, kL5Hz, Type::CODE_TYPE_Q);
        case Signal::kGlonassG1:
            return type(SatelliteSystem::kGlonass,
                        kGlonassG1Hz + glonass_channel * kGlonassG1ChannelHz, Type::CODE_TYPE_C);
        case Signal::kGlonassG2:
            return type(SatelliteSystem::kGlonass,
                        kGlonassG2Hz + glonass_channel * kGlonassG2ChannelHz, Type::CODE_TYPE_C);
        case Signal::kGalileoE1:
            return type(SatelliteSystem::kGalileo, kL1Hz, Type::CODE_TYPE_C);
        case Signal::kGalileoE5a:
            return type(SatelliteSystem::kGalileo, kL5Hz, Type::CODE_TYPE_Q);
        case Signal::kGalileoE5b:
            return type(SatelliteSystem::kGalileo, kE5bHz, Type::CODE_TYPE_Q);
        case Signal::kBeidouB1i:
            return type(SatelliteSystem::kBeidou, kBeidouB1iHz, Type::CODE_TYPE_I);
        case Signal::kBeidouB1c:
            return type(SatelliteSystem::kBeidou, kL1Hz, Type::CODE_TYPE_P);
        case Signal::kBeidouB2i:
            return type(SatelliteSystem::kBeidou, kE5bHz, Type::CODE_TYPE_I);
        case Signal::kBeidouB2aData:
            return type(SatelliteSystem::kBeidou, kL5Hz, Type::CODE_TYPE_D);
        case Signal::kBeidouB2aPilot:
            return type(SatelliteSystem::kBeidou, kL5Hz, Type::CODE_TYPE_P);
        case Signal::kQzssL1Ca:
            return type(SatelliteSystem::kQzss, kL1Hz, Type::CODE_TYPE_C);
        case Signal::kQzssL1s:
            return type(SatelliteSystem::kQzss, kL1Hz, Type::CODE_TYPE_Z);
        case Signal::kQzssL2C:
            return type(SatelliteSystem::kQzss, kL2Hz, Type::CODE_TYPE_L);
        case Signal::kQzssL5:
            return type(SatelliteSystem::kQzss, kL5Hz, Type::CODE_TYPE_Q);
        case Signal::kSbasL1:
            return type(SatelliteSystem::kSbas, kL1Hz, Type::CODE_TYPE_C);
        case Signal::kNavicL5:
            return type(SatelliteSystem::kNavic, kL5Hz, Type::CODE_TYPE_A);
    }
    return {};
}

GnssLocation ToLocation(const PositionReport& report, int64_t elapsed_ns, int64_t now_ms) {
    GnssLocation location;
    const auto set = [&location](const std::optional<float>& value, double* field, int flag) {
        if (!value) return;
        *field = *value;
        location.gnssLocationFlags |= flag;
    };
    if (report.latitude && report.longitude) {
        location.latitudeDegrees = *report.latitude;
        location.longitudeDegrees = *report.longitude;
        location.gnssLocationFlags |= GnssLocation::HAS_LAT_LONG;
    }
    set(report.altitude_m, &location.altitudeMeters, GnssLocation::HAS_ALTITUDE);
    set(report.speed_mps, &location.speedMetersPerSec, GnssLocation::HAS_SPEED);
    set(report.heading_deg, &location.bearingDegrees, GnssLocation::HAS_BEARING);
    set(report.horizontal_uncertainty_m, &location.horizontalAccuracyMeters,
        GnssLocation::HAS_HORIZONTAL_ACCURACY);
    set(report.vertical_uncertainty_m, &location.verticalAccuracyMeters,
        GnssLocation::HAS_VERTICAL_ACCURACY);
    set(report.speed_uncertainty_mps, &location.speedAccuracyMetersPerSecond,
        GnssLocation::HAS_SPEED_ACCURACY);
    set(report.heading_uncertainty_deg, &location.bearingAccuracyDegrees,
        GnssLocation::HAS_BEARING_ACCURACY);
    location.timestampMillis = report.utc_ms.value_or(now_ms);
    location.elapsedRealtime = ToElapsedRealtime(elapsed_ns);
    return location;
}

GnssLocation ToPastLocation(const PositionReport& report, int64_t elapsed_ns, int64_t now_ms) {
    int64_t age_ns = 0;
    if (report.utc_ms) {
        // The system's clock may be behind GNSS's, or may have been set since
        const int64_t age_ms = now_ms - static_cast<int64_t>(*report.utc_ms);
        age_ns = std::clamp<int64_t>(age_ms, 0, elapsed_ns / 1000000) * 1000000;
    }
    return ToLocation(report, elapsed_ns - age_ns, now_ms);
}

std::vector<IGnssCallback::GnssSvInfo> ToSvInfos(const std::vector<SatelliteInfo>& satellites,
                                                 const std::vector<SatelliteSignal>& used,
                                                 int64_t elapsed_ns) {
    using Flags = IGnssCallback::GnssSvFlags;
    std::vector<IGnssCallback::GnssSvInfo> infos;
    infos.reserve(satellites.size());
    for (const SatelliteInfo& satellite : satellites) {
        IGnssCallback::GnssSvInfo& info = infos.emplace_back();
        info.svid = satellite.source.satellite.id;
        info.constellation = ToConstellation(satellite.source.satellite.system);
        info.cN0Dbhz = ToAntennaCn0(satellite.cn0_dbhz);
        info.basebandCN0DbHz = satellite.cn0_dbhz;
        info.elevationDegrees = satellite.elevation_deg;
        info.azimuthDegrees = satellite.azimuth_deg;
        info.signalType =
                ToSignalType(satellite.source.signal, satellite.glonass_channel.value_or(0));
        info.carrierFrequencyHz = std::llround(info.signalType->carrierFrequencyHz);
        info.elapsedRealtime = ToElapsedRealtime(elapsed_ns);

        info.svFlag = static_cast<int>(Flags::HAS_CARRIER_FREQUENCY);
        if (satellite.has_ephemeris) info.svFlag |= static_cast<int>(Flags::HAS_EPHEMERIS_DATA);
        if (satellite.has_almanac) info.svFlag |= static_cast<int>(Flags::HAS_ALMANAC_DATA);
        if (std::ranges::find(used, satellite.source) != used.end()) {
            info.svFlag |= static_cast<int>(Flags::USED_IN_FIX);
        }
    }
    return infos;
}

GnssData MeasurementConverter::Convert(const MeasurementReport& report, int64_t elapsed_ns) {
    GnssData data;
    data.clock = ConvertClock(report.clock, elapsed_ns);
    data.elapsedRealtime = ToElapsedRealtime(elapsed_ns);
    data.isFullTracking = report.full_tracking;

    data.measurements.reserve(report.measurements.size());
    std::vector<Phase> phases;
    for (const SignalMeasurement& measurement : report.measurements) {
        GnssMeasurement& converted = data.measurements.emplace_back(ToMeasurement(measurement));
        ConvertPhase(measurement, &converted);
        ConvertOrbit(measurement, report.clock, &converted);
        ConvertInterSignalBias(ToInterSignalBias(measurement.source.signal, report.delays),
                               &converted);
        if (measurement.carrier_phase_cycles) {
            phases.push_back({measurement.source, measurement.cycle_slips});
        }
    }
    phases_ = std::move(phases);

    data.gnssAgcs.reserve(report.gains.size());
    for (const ReceiverGain& gain : report.gains) {
        data.gnssAgcs.push_back(
                {.agcLevelDb = gain.db,
                 .constellation = ToConstellation(gain.system),
                 .carrierFrequencyHz = std::llround(ToSignalType(gain.signal).carrierFrequencyHz)});
    }
    return data;
}

void MeasurementConverter::Skip(const MeasurementReport& report, int64_t elapsed_ns) {
    ConvertClock(report.clock, elapsed_ns);
    std::erase_if(phases_, [&report](const Phase& phase) {
        const auto now = std::ranges::find_if(
                report.measurements,
                [&phase](const SignalMeasurement& m) { return m.source == phase.source; });
        return now == report.measurements.end() || !now->carrier_phase_cycles;
    });
}

void MeasurementConverter::SetOrbit(const SatelliteOrbit& orbit) {
    const auto last = std::ranges::find(orbits_, orbit.satellite, &SatelliteOrbit::satellite);
    if (last == orbits_.end()) {
        orbits_.push_back(orbit);
    } else {
        *last = orbit;
    }
}

void MeasurementConverter::ConvertOrbit(const SignalMeasurement& from, const ReceiverClock& clock,
                                        GnssMeasurement* to) const {
    // The time of the signal's start is needed in full
    if (from.time_state != SignalMeasurement::TimeState::kFull || !clock.gps_time_ms) return;
    const auto orbit =
            std::ranges::find(orbits_, from.source.satellite, &SatelliteOrbit::satellite);
    if (orbit == orbits_.end()) return;

    // By the satellite's own clock, which counts days for GLONASS and weeks
    // for the others
    constexpr double kDayS = 24 * 3600;
    constexpr double kWeekS = 7 * kDayS;
    const double period_s =
            from.source.satellite.system == SatelliteSystem::kGlonass ? kDayS : kWeekS;
    double age_s =
            std::remainder(from.satellite_time_ns * 1e-9 - orbit->reference_time_s, period_s);
    age_s -= Evaluate(orbit->clock_bias_ms, age_s) * 1e-3;
    // Further away, polynomials of this degree are off by metres
    constexpr double kMaxAgeS = 150;
    if (std::abs(age_s) > kMaxAgeS) return;

    // None are lower, and none that are higher are used
    constexpr double kMinRadiusM = 2e7, kMaxRadiusM = 4.3e7;
    const auto& [x, y, z] = orbit->position_m;
    SatellitePvt& pvt = to->satellitePvt;
    pvt.satPosEcef = {.posXMeters = Evaluate(x, age_s),
                      .posYMeters = Evaluate(y, age_s),
                      .posZMeters = Evaluate(z, age_s),
                      .ureMeters = orbit->uncertainty_m};
    const double radius_m = std::hypot(pvt.satPosEcef.posXMeters, pvt.satPosEcef.posYMeters,
                                       pvt.satPosEcef.posZMeters);
    if (!(radius_m > kMinRadiusM && radius_m < kMaxRadiusM)) {
        pvt = {};
        return;
    }
    // The engine doesn't say how good its velocities are. GPS's performance
    // standard has this as the most for its satellites.
    constexpr double kRangeRateErrorMps = 0.006;
    pvt.satVelEcef = {.velXMps = EvaluateDerivative(x, age_s),
                      .velYMps = EvaluateDerivative(y, age_s),
                      .velZMps = EvaluateDerivative(z, age_s),
                      .ureRateMps = kRangeRateErrorMps};
    constexpr double kLightSpeedMPerMs = kLightSpeedMps * 1e-3;
    pvt.satClockInfo = {
            .satTimeCorrectionMeters = Evaluate(orbit->clock_bias_ms, age_s) * kLightSpeedMPerMs,
            .satClkDriftMps = EvaluateDerivative(orbit->clock_bias_ms, age_s) * kLightSpeedMPerMs};
    pvt.flags = SatellitePvt::HAS_POSITION_VELOCITY_CLOCK_INFO;

    if (orbit->ionosphere_m) {
        pvt.ionoDelayMeters = *orbit->ionosphere_m + orbit->ionosphere_mps * age_s;
        if (pvt.ionoDelayMeters > 0) pvt.flags |= SatellitePvt::HAS_IONO;
    }
    if (orbit->troposphere_m && *orbit->troposphere_m > 0) {
        pvt.tropoDelayMeters = *orbit->troposphere_m;
        pvt.flags |= SatellitePvt::HAS_TROPO;
    }

    // The engine has turned the ephemeris into a model of its own, whose
    // reference is this
    pvt.timeOfEphemerisSeconds = std::llround(*clock.gps_time_ms * 1e-3 - age_s);
    pvt.timeOfClockSeconds = pvt.timeOfEphemerisSeconds;
    // Android's has 8 bits, as GPS's
    if (orbit->issue_of_data && *orbit->issue_of_data <= UINT8_MAX) {
        pvt.issueOfDataEphemeris = *orbit->issue_of_data;
    }
    pvt.ephemerisSource = ToEphemerisSource(orbit->source);
    to->flags |= GnssMeasurement::HAS_SATELLITE_PVT;
}

void MeasurementConverter::ConvertPhase(const SignalMeasurement& from, GnssMeasurement* to) const {
    if (!from.carrier_phase_cycles) return;

    // Taken to grow with the distance, like the pseudorange: the service's
    // header doesn't say
    const double wavelength_m = kLightSpeedMps / to->signalType.carrierFrequencyHz;
    to->accumulatedDeltaRangeM = *from.carrier_phase_cycles * wavelength_m;
    // There's no uncertainty in the report. This is the thermal noise of a
    // phase-locked loop of the usual bandwidth, at the signal's strength.
    constexpr double kLoopBandwidthHz = 15;
    const double cn0_hz = std::pow(10, from.cn0_dbhz / 10);
    to->accumulatedDeltaRangeUncertaintyM =
            wavelength_m / (2 * std::numbers::pi) * std::sqrt(kLoopBandwidthHz / cn0_hz);

    to->accumulatedDeltaRangeState = GnssMeasurement::ADR_STATE_VALID;
    const auto last = std::ranges::find(phases_, from.source, &Phase::source);
    if (last == phases_.end()) {
        to->accumulatedDeltaRangeState |= GnssMeasurement::ADR_STATE_RESET;
    } else if (last->cycle_slips != from.cycle_slips) {
        to->accumulatedDeltaRangeState |= GnssMeasurement::ADR_STATE_CYCLE_SLIP;
    }
}

GnssClock MeasurementConverter::ConvertClock(const ReceiverClock& clock, int64_t elapsed_ns) {
    GnssClock result;
    result.referenceSignalTypeForIsb = ToSignalType(Signal::kGpsL1Ca);

    if (clock.counter_ms) {
        result.timeNs = *clock.counter_ms * 1000000LL;
        // The counter restarts with the receiver
        if (last_counter_ms_ && *clock.counter_ms <= *last_counter_ms_) {
            discontinuities_++;
            ForgetPhases();
        }
    } else {
        // Not the receiver's clock: good for this epoch, but not to compare
        // it with others
        result.timeNs = elapsed_ns;
        discontinuities_++;
        ForgetPhases();
    }
    last_counter_ms_ = clock.counter_ms;
    result.hwClockDiscontinuityCount = discontinuities_;

    if (clock.gps_time_ms) {
        // GPS time = timeNs - (fullBiasNs + biasNs)
        const double bias_ns = clock.bias_ms * 1e6;
        const double whole_bias_ns = std::floor(bias_ns);
        result.fullBiasNs = result.timeNs - *clock.gps_time_ms * 1000000LL +
                            static_cast<int64_t>(whole_bias_ns);
        result.biasNs = bias_ns - whole_bias_ns;
        result.biasUncertaintyNs = clock.bias_uncertainty_ms * 1e6;
        result.gnssClockFlags |=
                GnssClock::HAS_FULL_BIAS | GnssClock::HAS_BIAS | GnssClock::HAS_BIAS_UNCERTAINTY;
    }
    if (clock.leap_seconds) {
        result.leapSecond = *clock.leap_seconds;
        result.gnssClockFlags |= GnssClock::HAS_LEAP_SECOND;
    }
    if (clock.drift_mps) {
        constexpr double kNspsPerMps = 1e9 / kLightSpeedMps;
        result.driftNsps = *clock.drift_mps * kNspsPerMps;
        result.driftUncertaintyNsps = clock.drift_uncertainty_mps * kNspsPerMps;
        result.gnssClockFlags |= GnssClock::HAS_DRIFT | GnssClock::HAS_DRIFT_UNCERTAINTY;
    }
    return result;
}

uint32_t ToAssistanceData(IGnss::GnssAidingData data) {
    using Data = IGnss::GnssAidingData;
    static constexpr struct {
        Data from;
        AssistanceData to;
    } kData[] = {
            {Data::EPHEMERIS, kAssistEphemeris},
            {Data::ALMANAC, kAssistAlmanac},
            {Data::POSITION, kAssistPosition},
            {Data::TIME, kAssistTime},
            {Data::IONO, kAssistIonosphere},
            {Data::UTC, kAssistUtc},
            {Data::HEALTH, kAssistHealth},
            {Data::SVDIR, kAssistSatelliteDirections},
            {Data::SVSTEER, kAssistSatelliteSteering},
            {Data::SADATA, kAssistSensitivity},
            {Data::RTI, kAssistIntegrity},
            {Data::CELLDB_INFO, kAssistCells},
    };
    uint32_t result = 0;
    for (const auto& entry : kData) {
        if (static_cast<int>(data) & static_cast<int>(entry.from)) result |= entry.to;
    }
    return result;
}

}  // namespace gts6lwifi::gnss
