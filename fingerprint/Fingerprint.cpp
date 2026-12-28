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

#define LOG_TAG "gts6lwifi-fingerprint"

#include "Fingerprint.h"

#include <android-base/logging.h>

namespace gts6lwifi {

using ndk::ScopedAStatus;

namespace {

constexpr int32_t kSensorId = 0;

// On the panel, in pixels. It is a landscape one, so these are its right edge
// and middle: the bottom of the tablet held upright, for which stock has them
// as 800 and 2386.
constexpr int32_t kSensorX = 2386;
constexpr int32_t kSensorY = 800;
constexpr int32_t kSensorRadius = 83;

}  // namespace

ScopedAStatus Fingerprint::getSensorProps(std::vector<fingerprint::SensorProps>* out) {
    common::ComponentInfo component;
    component.componentId = "sensor";
    component.hardwareVersion = "egistec/et713";

    fingerprint::location::UnderDisplayLocation underDisplay;
    underDisplay.sensorLocationXPixels = kSensorX;
    underDisplay.sensorLocationYPixels = kSensorY;
    underDisplay.sensorRadiusPixels = kSensorRadius;
    fingerprint::SensorLocation location;
    location.sensorLocationData =
            fingerprint::SensorLocationData::make<
                    fingerprint::SensorLocationData::underDisplayLocation>(underDisplay);

    fingerprint::SensorProps props;
    props.commonProps.sensorId = kSensorId;
    props.commonProps.sensorStrength = common::SensorStrength::STRONG;
    props.commonProps.maxEnrollmentsPerUser = UserStorage::kMaxFingers;
    props.commonProps.componentInfo = {component};
    props.sensorType = fingerprint::FingerprintSensorType::UNDER_DISPLAY_OPTICAL;
    props.sensorLocations = {location};
    props.supportsNavigationGestures = false;
    props.supportsDetectInteraction = true;
    // SystemUI watches the touches, and shows the spot that lights the finger
    props.halHandlesDisplayTouches = false;
    props.halControlsIllumination = false;
    *out = {props};
    return ScopedAStatus::ok();
}

ScopedAStatus Fingerprint::createSession(
        int32_t sensorId, int32_t userId,
        const std::shared_ptr<fingerprint::ISessionCallback>& callback,
        std::shared_ptr<fingerprint::ISession>* out) {
    if (sensorId != kSensorId || userId < 0 || !callback) {
        return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    std::lock_guard lock(mMutex);
    if (const auto previous = mSession.lock(); previous && !previous->isClosed()) {
        // Android restarted, and forgot it
        LOG(WARNING) << "the last session wasn't closed";
        previous->close();
    }
    const Matcher::User user = {userId, UserStorage(mDirectory(userId))};
    const auto session = ndk::SharedRefBase::make<Session>(mHardware, user, callback);
    mSession = session;
    *out = session;
    return ScopedAStatus::ok();
}

}  // namespace gts6lwifi
