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

#include <memory>

#include <aidl/android/hardware/gnss/BnGnssGeofence.h>

#include "CallbackHolder.h"
#include "LocEngine.h"

namespace gts6lwifi::gnss {

class GnssGeofence : public aidl::android::hardware::gnss::BnGnssGeofence {
  public:
    explicit GnssGeofence(LocEngine* engine);

    ndk::ScopedAStatus setCallback(
            const std::shared_ptr<aidl::android::hardware::gnss::IGnssGeofenceCallback>& callback)
            override;
    ndk::ScopedAStatus addGeofence(int32_t geofenceId, double latitudeDegrees,
                                   double longitudeDegrees, double radiusMeters,
                                   int32_t lastTransition, int32_t monitorTransitions,
                                   int32_t notificationResponsivenessMs,
                                   int32_t unknownTimerMs) override;
    ndk::ScopedAStatus pauseGeofence(int32_t geofenceId) override;
    ndk::ScopedAStatus resumeGeofence(int32_t geofenceId, int32_t monitorTransitions) override;
    ndk::ScopedAStatus removeGeofence(int32_t geofenceId) override;

    // On the engine's thread
    void ReportBreach(int id, const GeofenceBreach& breach);
    void ReportAvailability(bool available);

  private:
    // Tells the client how a call of its went, through this callback
    using ResultCallback = ndk::ScopedAStatus (
            aidl::android::hardware::gnss::IGnssGeofenceCallback::*)(int32_t geofenceId,
                                                                     int32_t status);
    void ReportResult(ResultCallback report, int id, int status);
    LocEngine::Done ReportWhenDone(ResultCallback report, int id);

    LocEngine* const engine_;
    CallbackHolder<aidl::android::hardware::gnss::IGnssGeofenceCallback> callback_;
};

}  // namespace gts6lwifi::gnss
