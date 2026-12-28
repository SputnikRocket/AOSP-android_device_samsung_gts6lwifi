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

#include "Gnss.h"

#include <algorithm>

#include "Clocks.h"
#include "Conversions.h"

namespace gts6lwifi::gnss {

using aidl_gnss::GnssLocation;
using aidl_gnss::GnssSignalType;
using aidl_gnss::IGnssCallback;
using ndk::ScopedAStatus;

namespace {

ScopedAStatus InvalidArgument() {
    return ScopedAStatus::fromServiceSpecificError(aidl_gnss::IGnss::ERROR_INVALID_ARGUMENT);
}

// For the extensions there aren't: with an error, not a null interface, the
// framework knows not to use them
ScopedAStatus Unsupported() {
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

}  // namespace

Gnss::Gnss()
    : callback_([this] { close(); }),
      batching_(ndk::SharedRefBase::make<GnssBatching>(&engine_)),
      debug_(ndk::SharedRefBase::make<GnssDebug>()),
      geofence_(ndk::SharedRefBase::make<GnssGeofence>(&engine_)),
      measurement_(ndk::SharedRefBase::make<GnssMeasurementInterface>(&engine_)),
      power_(ndk::SharedRefBase::make<GnssPowerIndication>(&engine_)),
      psds_(ndk::SharedRefBase::make<GnssPsds>(&engine_)),
      // Those that every receiver of this modem takes. Which others there are
      // depends on the model's antenna and amplifiers, so on what turns up.
      signals_({Signal::kGpsL1Ca, Signal::kGlonassG1, Signal::kGalileoE1, Signal::kBeidouB1i,
                Signal::kQzssL1Ca, Signal::kSbasL1}),
      engine_(this) {}

ScopedAStatus Gnss::setCallback(const std::shared_ptr<IGnssCallback>& callback) {
    if (!callback) return InvalidArgument();
    callback_.Set(callback);
    engine_.SetEnabled(true);

    ReportCapabilities();
    callback->gnssSetSystemInfoCb({.yearOfHw = 2019, .name = "Qualcomm SM8150 modem"});
    ReportSignals();
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::close() {
    callback_.Clear();
    engine_.SetEnabled(false);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::start() {
    engine_.SetPositionsWanted(true);
    ReportStatus(IGnssCallback::GnssStatusValue::SESSION_BEGIN);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::stop() {
    engine_.SetPositionsWanted(false);
    ReportStatus(IGnssCallback::GnssStatusValue::SESSION_END);
    return ScopedAStatus::ok();
}

// The mode doesn't matter: without assistance, the engine works on its own
ScopedAStatus Gnss::setPositionMode(const PositionModeOptions& options) {
    if (options.minIntervalMs < 0 || options.preferredAccuracyMeters < 0) return InvalidArgument();
    engine_.SetPositionConfig(
            {.single = options.recurrence == GnssPositionRecurrence::RECURRENCE_SINGLE,
             .interval_ms = ToIntervalMs(options.minIntervalMs),
             .accuracy_m = static_cast<uint32_t>(options.preferredAccuracyMeters),
             .power = options.lowPowerMode ? PowerMode::kLow : PowerMode::kNormal});
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::startSvStatus() {
    engine_.SetSatellitesWanted(true);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::stopSvStatus() {
    engine_.SetSatellitesWanted(false);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::startNmea() {
    engine_.SetNmeaWanted(true);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::stopNmea() {
    engine_.SetNmeaWanted(false);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::injectTime(int64_t timeMs, int64_t timeReferenceMs, int32_t uncertaintyMs) {
    if (uncertaintyMs < 0) return InvalidArgument();
    engine_.InjectTime(timeMs, timeReferenceMs, uncertaintyMs);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::injectLocation(const GnssLocation& location) {
    constexpr int kNeeded = GnssLocation::HAS_LAT_LONG | GnssLocation::HAS_HORIZONTAL_ACCURACY;
    if ((location.gnssLocationFlags & kNeeded) != kNeeded) return InvalidArgument();
    engine_.InjectPosition(location.latitudeDegrees, location.longitudeDegrees,
                           location.horizontalAccuracyMeters);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::injectBestLocation(const GnssLocation& location) {
    return injectLocation(location);
}

ScopedAStatus Gnss::deleteAidingData(GnssAidingData aidingDataFlags) {
    if (aidingDataFlags == GnssAidingData::ALL) {
        engine_.DeleteAllAssistance();
    } else if (const uint32_t data = ToAssistanceData(aidingDataFlags)) {
        engine_.DeleteAssistance(data);
    }
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionPsds(std::shared_ptr<aidl_gnss::IGnssPsds>* _aidl_return) {
    *_aidl_return = psds_;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionGnssConfiguration(
        std::shared_ptr<aidl_gnss::IGnssConfiguration>* _aidl_return) {
    *_aidl_return = ndk::SharedRefBase::make<GnssConfiguration>(&engine_);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionGnssMeasurement(
        std::shared_ptr<aidl_gnss::IGnssMeasurementInterface>* _aidl_return) {
    *_aidl_return = measurement_;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionGnssPowerIndication(
        std::shared_ptr<aidl_gnss::IGnssPowerIndication>* _aidl_return) {
    *_aidl_return = power_;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionGnssBatching(
        std::shared_ptr<aidl_gnss::IGnssBatching>* _aidl_return) {
    *_aidl_return = batching_;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionGnssGeofence(
        std::shared_ptr<aidl_gnss::IGnssGeofence>* _aidl_return) {
    *_aidl_return = geofence_;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionGnssNavigationMessage(
        std::shared_ptr<aidl_gnss::IGnssNavigationMessageInterface>*) {
    return Unsupported();
}

ScopedAStatus Gnss::getExtensionAGnss(std::shared_ptr<aidl_gnss::IAGnss>* _aidl_return) {
    *_aidl_return = ndk::SharedRefBase::make<AGnss>();
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionAGnssRil(std::shared_ptr<aidl_gnss::IAGnssRil>* _aidl_return) {
    *_aidl_return = ndk::SharedRefBase::make<AGnssRil>();
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionGnssDebug(std::shared_ptr<aidl_gnss::IGnssDebug>* _aidl_return) {
    *_aidl_return = debug_;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionGnssVisibilityControl(
        std::shared_ptr<aidl_gnss::visibility_control::IGnssVisibilityControl>* _aidl_return) {
    *_aidl_return = ndk::SharedRefBase::make<GnssVisibilityControl>(&engine_);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionGnssAntennaInfo(
        std::shared_ptr<aidl_gnss::IGnssAntennaInfo>* _aidl_return) {
    *_aidl_return = ndk::SharedRefBase::make<GnssAntennaInfo>();
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionMeasurementCorrections(
        std::shared_ptr<aidl_gnss::measurement_corrections::IMeasurementCorrectionsInterface>*) {
    return Unsupported();
}

ScopedAStatus Gnss::getExtensionGnssAssistanceInterface(
        std::shared_ptr<aidl_gnss::gnss_assistance::IGnssAssistanceInterface>*) {
    return Unsupported();
}

void Gnss::OnPosition(const PositionReport& report) {
    const GnssLocation location = ToLocation(report, ElapsedNs(), NowMs());
    if (!(location.gnssLocationFlags & GnssLocation::HAS_LAT_LONG)) return;
    debug_->SetLocation(location);
    if (auto callback = callback_.Get()) callback->gnssLocationCb(location);
}

void Gnss::OnSatellites(const std::vector<SatelliteInfo>& satellites,
                        const std::vector<SatelliteSignal>& used) {
    debug_->SetSatellites(satellites);
    LearnSignals(satellites);
    if (auto callback = callback_.Get()) {
        callback->gnssSvStatusCb(ToSvInfos(satellites, used, ElapsedNs()));
    }
}

void Gnss::OnNmea(const std::string& sentence) {
    if (auto callback = callback_.Get()) callback->gnssNmeaCb(NowMs(), sentence);
}

void Gnss::OnMeasurements(const MeasurementReport& report) {
    measurement_->Report(report, ElapsedNs());
}

void Gnss::OnSatelliteOrbit(const SatelliteOrbit& orbit) {
    measurement_->SetOrbit(orbit);
    // Not every version of the modem has to send them
    if (!has_orbits_.exchange(true)) ReportCapabilities();
}

void Gnss::OnTimeRequest() {
    if (auto callback = callback_.Get()) callback->gnssRequestTimeCb();
}

void Gnss::OnPositionRequest() {
    // From another source than GNSS, and not for an emergency call
    if (auto callback = callback_.Get()) callback->gnssRequestLocationCb(true, false);
}

void Gnss::OnOrbitsRequest() {
    psds_->RequestDownload();
}

void Gnss::OnBatchSize(uint32_t positions) {
    batching_->SetSize(positions);
}

void Gnss::OnBatch(const std::vector<PositionReport>& reports) {
    batching_->Report(reports);
}

void Gnss::OnGeofenceBreach(int id, const GeofenceBreach& breach) {
    geofence_->ReportBreach(id, breach);
}

void Gnss::OnGeofenceAvailability(bool available) {
    geofence_->ReportAvailability(available);
}

void Gnss::OnEnergy(std::optional<double> energy_mj) {
    power_->OnEnergy(energy_mj, ElapsedNs());
}

void Gnss::LearnSignals(const std::vector<SatelliteInfo>& satellites) {
    bool learned = false;
    {
        std::lock_guard lock(signals_mutex_);
        for (const SatelliteInfo& satellite : satellites) {
            // The engine lists those it only looks for, too
            if (satellite.cn0_dbhz <= 0) continue;
            if (std::ranges::find(signals_, satellite.source.signal) != signals_.end()) continue;
            signals_.push_back(satellite.source.signal);
            learned = true;
        }
    }
    if (learned) ReportSignals();
}

void Gnss::ReportCapabilities() {
    int capabilities =
            IGnssCallback::CAPABILITY_SCHEDULING | IGnssCallback::CAPABILITY_SINGLE_SHOT |
            IGnssCallback::CAPABILITY_GEOFENCING | IGnssCallback::CAPABILITY_MEASUREMENTS |
            IGnssCallback::CAPABILITY_LOW_POWER_MODE |
            IGnssCallback::CAPABILITY_SATELLITE_BLOCKLIST;
    if (has_orbits_) capabilities |= IGnssCallback::CAPABILITY_SATELLITE_PVT;
    if (auto callback = callback_.Get()) callback->gnssSetCapabilitiesCb(capabilities);
}

void Gnss::ReportSignals() {
    std::vector<GnssSignalType> types;
    {
        std::lock_guard lock(signals_mutex_);
        for (const Signal signal : signals_) types.push_back(ToSignalType(signal));
    }
    if (auto callback = callback_.Get()) callback->gnssSetSignalTypeCapabilitiesCb(types);
}

void Gnss::ReportStatus(IGnssCallback::GnssStatusValue status) {
    if (auto callback = callback_.Get()) callback->gnssStatusCb(status);
}

}  // namespace gts6lwifi::gnss
