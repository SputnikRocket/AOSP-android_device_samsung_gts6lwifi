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

#include <cstdint>
#include <optional>
#include <vector>

#include <aidl/android/hardware/gnss/ElapsedRealtime.h>
#include <aidl/android/hardware/gnss/GnssConstellationType.h>
#include <aidl/android/hardware/gnss/GnssData.h>
#include <aidl/android/hardware/gnss/GnssLocation.h>
#include <aidl/android/hardware/gnss/GnssSignalType.h>
#include <aidl/android/hardware/gnss/IGnss.h>
#include <aidl/android/hardware/gnss/IGnssCallback.h>

#include "LocProtocol.h"

// From the modem's reports to Android's
namespace gts6lwifi::gnss {

aidl::android::hardware::gnss::ElapsedRealtime ToElapsedRealtime(int64_t elapsed_ns);

aidl::android::hardware::gnss::GnssConstellationType ToConstellation(SatelliteSystem system);

SatelliteSystem ToSystem(aidl::android::hardware::gnss::GnssConstellationType constellation);

aidl::android::hardware::gnss::GnssSignalType ToSignalType(Signal signal, int glonass_channel = 0);

// now_ms: the time, if the report has none
aidl::android::hardware::gnss::GnssLocation ToLocation(const PositionReport& report,
                                                       int64_t elapsed_ns, int64_t now_ms);

// For a report that's older than its message
aidl::android::hardware::gnss::GnssLocation ToPastLocation(const PositionReport& report,
                                                           int64_t elapsed_ns, int64_t now_ms);

std::vector<aidl::android::hardware::gnss::IGnssCallback::GnssSvInfo> ToSvInfos(
        const std::vector<SatelliteInfo>& satellites, const std::vector<SatelliteSignal>& used,
        int64_t elapsed_ns);

// Android's measurements want to know when the receiver's clock jumped, and
// when a carrier's phase did
class MeasurementConverter {
  public:
    aidl::android::hardware::gnss::GnssData Convert(const MeasurementReport& report,
                                                    int64_t elapsed_ns);

    // For those in between that aren't reported: what happened to the clock and
    // the phases in the meantime counts for the next report
    void Skip(const MeasurementReport& report, int64_t elapsed_ns);

    // For the measurements after it, in place of the satellite's last one
    void SetOrbit(const SatelliteOrbit& orbit);

    // There may have been epochs that weren't reported
    void ForgetPhases() { phases_.clear(); }

  private:
    struct Phase {
        SatelliteSignal source;
        std::optional<uint8_t> cycle_slips;
    };

    void ConvertOrbit(const SignalMeasurement& from, const ReceiverClock& clock,
                      aidl::android::hardware::gnss::GnssMeasurement* to) const;
    void ConvertPhase(const SignalMeasurement& from,
                      aidl::android::hardware::gnss::GnssMeasurement* to) const;
    // Forgets the phases if the clock jumped
    aidl::android::hardware::gnss::GnssClock ConvertClock(const ReceiverClock& clock,
                                                          int64_t elapsed_ns);

    std::optional<uint32_t> last_counter_ms_;
    int32_t discontinuities_ = 0;
    // Those tracked since the last epoch that was reported
    std::vector<Phase> phases_;
    std::vector<SatelliteOrbit> orbits_;
};

// To AssistanceData, but for ALL
uint32_t ToAssistanceData(aidl::android::hardware::gnss::IGnss::GnssAidingData data);

}  // namespace gts6lwifi::gnss
