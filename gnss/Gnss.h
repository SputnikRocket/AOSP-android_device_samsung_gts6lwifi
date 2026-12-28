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

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <aidl/android/hardware/gnss/BnGnss.h>
#include <android-base/thread_annotations.h>

#include "CallbackHolder.h"
#include "GnssBatching.h"
#include "GnssConfiguration.h"
#include "GnssDebug.h"
#include "GnssGeofence.h"
#include "GnssMeasurementInterface.h"
#include "GnssPowerIndication.h"
#include "GnssPsds.h"
#include "GnssVisibilityControl.h"
#include "LocEngine.h"
#include "MinimalExtensions.h"

namespace gts6lwifi::gnss {

// The GNSS HAL, over the location service of the modem's firmware
class Gnss : public aidl::android::hardware::gnss::BnGnss, private LocEngine::Listener {
  public:
    Gnss();

    // False if the modem can't be reached, now or ever
    bool Init() { return engine_.Init(); }

    ndk::ScopedAStatus setCallback(
            const std::shared_ptr<aidl_gnss::IGnssCallback>& callback) override;
    ndk::ScopedAStatus close() override;
    ndk::ScopedAStatus start() override;
    ndk::ScopedAStatus stop() override;
    ndk::ScopedAStatus setPositionMode(const PositionModeOptions& options) override;
    ndk::ScopedAStatus startSvStatus() override;
    ndk::ScopedAStatus stopSvStatus() override;
    ndk::ScopedAStatus startNmea() override;
    ndk::ScopedAStatus stopNmea() override;
    ndk::ScopedAStatus injectTime(int64_t timeMs, int64_t timeReferenceMs,
                                  int32_t uncertaintyMs) override;
    ndk::ScopedAStatus injectLocation(const aidl_gnss::GnssLocation& location) override;
    ndk::ScopedAStatus injectBestLocation(const aidl_gnss::GnssLocation& location) override;
    ndk::ScopedAStatus deleteAidingData(GnssAidingData aidingDataFlags) override;

    ndk::ScopedAStatus getExtensionPsds(
            std::shared_ptr<aidl_gnss::IGnssPsds>* _aidl_return) override;
    ndk::ScopedAStatus getExtensionGnssConfiguration(
            std::shared_ptr<aidl_gnss::IGnssConfiguration>* _aidl_return) override;
    ndk::ScopedAStatus getExtensionGnssMeasurement(
            std::shared_ptr<aidl_gnss::IGnssMeasurementInterface>* _aidl_return) override;
    ndk::ScopedAStatus getExtensionGnssPowerIndication(
            std::shared_ptr<aidl_gnss::IGnssPowerIndication>* _aidl_return) override;
    ndk::ScopedAStatus getExtensionGnssBatching(
            std::shared_ptr<aidl_gnss::IGnssBatching>* _aidl_return) override;
    ndk::ScopedAStatus getExtensionGnssGeofence(
            std::shared_ptr<aidl_gnss::IGnssGeofence>* _aidl_return) override;
    ndk::ScopedAStatus getExtensionGnssNavigationMessage(
            std::shared_ptr<aidl_gnss::IGnssNavigationMessageInterface>* _aidl_return) override;
    ndk::ScopedAStatus getExtensionAGnss(std::shared_ptr<aidl_gnss::IAGnss>* _aidl_return) override;
    ndk::ScopedAStatus getExtensionAGnssRil(
            std::shared_ptr<aidl_gnss::IAGnssRil>* _aidl_return) override;
    ndk::ScopedAStatus getExtensionGnssDebug(
            std::shared_ptr<aidl_gnss::IGnssDebug>* _aidl_return) override;
    ndk::ScopedAStatus getExtensionGnssVisibilityControl(
            std::shared_ptr<aidl_gnss::visibility_control::IGnssVisibilityControl>* _aidl_return)
            override;
    ndk::ScopedAStatus getExtensionGnssAntennaInfo(
            std::shared_ptr<aidl_gnss::IGnssAntennaInfo>* _aidl_return) override;
    ndk::ScopedAStatus getExtensionMeasurementCorrections(
            std::shared_ptr<aidl_gnss::measurement_corrections::IMeasurementCorrectionsInterface>*
                    _aidl_return) override;
    ndk::ScopedAStatus getExtensionGnssAssistanceInterface(
            std::shared_ptr<aidl_gnss::gnss_assistance::IGnssAssistanceInterface>* _aidl_return)
            override;

  private:
    // On the engine's thread
    void OnPosition(const PositionReport& report) override;
    void OnSatellites(const std::vector<SatelliteInfo>& satellites,
                      const std::vector<SatelliteSignal>& used) override;
    void OnNmea(const std::string& sentence) override;
    void OnMeasurements(const MeasurementReport& report) override;
    void OnSatelliteOrbit(const SatelliteOrbit& orbit) override;
    void OnTimeRequest() override;
    void OnPositionRequest() override;
    void OnOrbitsRequest() override;
    void OnBatchSize(uint32_t positions) override;
    void OnBatch(const std::vector<PositionReport>& reports) override;
    void OnGeofenceBreach(int id, const GeofenceBreach& breach) override;
    void OnGeofenceAvailability(bool available) override;
    void OnEnergy(std::optional<double> energy_mj) override;

    // Tells the framework of signals that the engine wasn't known to take
    void LearnSignals(const std::vector<SatelliteInfo>& satellites) EXCLUDES(signals_mutex_);
    void ReportCapabilities();
    void ReportSignals() EXCLUDES(signals_mutex_);
    void ReportStatus(aidl_gnss::IGnssCallback::GnssStatusValue status);

    CallbackHolder<aidl_gnss::IGnssCallback> callback_;
    const std::shared_ptr<GnssBatching> batching_;
    const std::shared_ptr<GnssDebug> debug_;
    const std::shared_ptr<GnssGeofence> geofence_;
    const std::shared_ptr<GnssMeasurementInterface> measurement_;
    const std::shared_ptr<GnssPowerIndication> power_;
    const std::shared_ptr<GnssPsds> psds_;

    std::atomic<bool> has_orbits_ = false;

    std::mutex signals_mutex_;
    std::vector<Signal> signals_ GUARDED_BY(signals_mutex_);

    // Last, for its thread to stop before the rest goes
    LocEngine engine_;
};

}  // namespace gts6lwifi::gnss
