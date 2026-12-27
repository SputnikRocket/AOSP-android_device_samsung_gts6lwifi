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

#include "GnssGeofence.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include <aidl/android/hardware/gnss/IGnss.h>

#include "Clocks.h"
#include "Conversions.h"

namespace gts6lwifi::gnss {

using aidl::android::hardware::gnss::IGnss;
using aidl::android::hardware::gnss::IGnssGeofenceCallback;
using ndk::ScopedAStatus;

namespace {

// UNCERTAIN is a valid thing to ask for, but the modem has no word for it. It
// says when it can't watch geofences at all: see ReportAvailability().
std::optional<GeofenceBreaches> ToBreaches(int transitions) {
    constexpr int kAll = IGnssGeofenceCallback::ENTERED | IGnssGeofenceCallback::EXITED |
                         IGnssGeofenceCallback::UNCERTAIN;
    if (transitions == 0 || (transitions & ~kAll)) return std::nullopt;
    return GeofenceBreaches{.entering = (transitions & IGnssGeofenceCallback::ENTERED) != 0,
                            .leaving = (transitions & IGnssGeofenceCallback::EXITED) != 0};
}

int ToResult(LocStatus status) {
    switch (status) {
        case LocStatus::kSuccess:
            return IGnssGeofenceCallback::OPERATION_SUCCESS;
        case LocStatus::kMaxGeofences:
            return IGnssGeofenceCallback::ERROR_TOO_MANY_GEOFENCES;
        case LocStatus::kGeofenceExists:
            return IGnssGeofenceCallback::ERROR_ID_EXISTS;
        case LocStatus::kUnknownGeofence:
            return IGnssGeofenceCallback::ERROR_ID_UNKNOWN;
        default:
            return IGnssGeofenceCallback::ERROR_GENERIC;
    }
}

}  // namespace

GnssGeofence::GnssGeofence(LocEngine* engine)
    : engine_(engine), callback_([this] { engine_->RemoveAllGeofences(); }) {}

// The framework calls this whenever location is turned on, and expects its
// geofences to still be there
ScopedAStatus GnssGeofence::setCallback(const std::shared_ptr<IGnssGeofenceCallback>& callback) {
    if (!callback) return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_INVALID_ARGUMENT);
    callback_.Set(callback);
    return ScopedAStatus::ok();
}

ScopedAStatus GnssGeofence::addGeofence(int32_t geofenceId, double latitudeDegrees,
                                        double longitudeDegrees, double radiusMeters,
                                        int32_t lastTransition, int32_t monitorTransitions,
                                        int32_t notificationResponsivenessMs,
                                        int32_t /* unknownTimerMs */) {
    constexpr double kMaxRadiusM = 20e6;  // half way around the Earth
    constexpr int kMaxResponsivenessS = 65535;

    const auto report = &IGnssGeofenceCallback::gnssGeofenceAddCb;
    const std::optional<GeofenceBreaches> wanted = ToBreaches(monitorTransitions);
    if (!wanted) {
        ReportResult(report, geofenceId, IGnssGeofenceCallback::ERROR_INVALID_TRANSITION);
        return ScopedAStatus::ok();
    }
    // Written so that NaN is refused too
    if (!(std::abs(latitudeDegrees) <= 90) || !(std::abs(longitudeDegrees) <= 180) ||
        !(radiusMeters > 0)) {
        ReportResult(report, geofenceId, IGnssGeofenceCallback::ERROR_GENERIC);
        return ScopedAStatus::ok();
    }
    const GeofenceConfig config = {
            .latitude = latitudeDegrees,
            .longitude = longitudeDegrees,
            .radius_m = static_cast<uint32_t>(std::ceil(std::min(radiusMeters, kMaxRadiusM))),
            .responsiveness_s = static_cast<uint32_t>(
                    std::clamp(notificationResponsivenessMs / 1000, 1, kMaxResponsivenessS)),
    };
    std::optional<bool> last_entered;
    if (lastTransition == IGnssGeofenceCallback::ENTERED) last_entered = true;
    if (lastTransition == IGnssGeofenceCallback::EXITED) last_entered = false;
    engine_->AddGeofence(geofenceId, config, *wanted, last_entered,
                         ReportWhenDone(report, geofenceId));
    return ScopedAStatus::ok();
}

ScopedAStatus GnssGeofence::pauseGeofence(int32_t geofenceId) {
    engine_->PauseGeofence(geofenceId,
                           ReportWhenDone(&IGnssGeofenceCallback::gnssGeofencePauseCb, geofenceId));
    return ScopedAStatus::ok();
}

ScopedAStatus GnssGeofence::resumeGeofence(int32_t geofenceId, int32_t monitorTransitions) {
    const auto report = &IGnssGeofenceCallback::gnssGeofenceResumeCb;
    if (const std::optional<GeofenceBreaches> wanted = ToBreaches(monitorTransitions)) {
        engine_->ResumeGeofence(geofenceId, *wanted, ReportWhenDone(report, geofenceId));
    } else {
        ReportResult(report, geofenceId, IGnssGeofenceCallback::ERROR_INVALID_TRANSITION);
    }
    return ScopedAStatus::ok();
}

ScopedAStatus GnssGeofence::removeGeofence(int32_t geofenceId) {
    engine_->RemoveGeofence(
            geofenceId, ReportWhenDone(&IGnssGeofenceCallback::gnssGeofenceRemoveCb, geofenceId));
    return ScopedAStatus::ok();
}

void GnssGeofence::ReportBreach(int id, const GeofenceBreach& breach) {
    const auto callback = callback_.Get();
    if (!callback) return;
    const auto location = ToPastLocation(breach.position, ElapsedNs(), NowMs());
    callback->gnssGeofenceTransitionCb(
            id, location,
            breach.entered ? IGnssGeofenceCallback::ENTERED : IGnssGeofenceCallback::EXITED,
            location.timestampMillis);
}

void GnssGeofence::ReportAvailability(bool available) {
    if (const auto callback = callback_.Get()) {
        callback->gnssGeofenceStatusCb(
                available ? IGnssGeofenceCallback::AVAILABLE : IGnssGeofenceCallback::UNAVAILABLE,
                ToPastLocation({}, ElapsedNs(), NowMs()));
    }
}

void GnssGeofence::ReportResult(ResultCallback report, int id, int status) {
    if (const auto callback = callback_.Get()) (callback.get()->*report)(id, status);
}

LocEngine::Done GnssGeofence::ReportWhenDone(ResultCallback report, int id) {
    return [=, this](LocStatus status) { ReportResult(report, id, ToResult(status)); };
}

}  // namespace gts6lwifi::gnss
