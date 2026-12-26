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

#include "GnssMeasurementInterface.h"

#include <algorithm>

#include <aidl/android/hardware/gnss/IGnss.h>

namespace gts6lwifi::gnss {

using aidl::android::hardware::gnss::IGnss;
using aidl::android::hardware::gnss::IGnssMeasurementCallback;
using ndk::ScopedAStatus;

GnssMeasurementInterface::GnssMeasurementInterface(LocEngine* engine)
    : engine_(engine), callback_([this] { close(); }) {}

ScopedAStatus GnssMeasurementInterface::setCallback(
        const std::shared_ptr<IGnssMeasurementCallback>& callback, bool enableFullTracking,
        bool enableCorrVecOutputs) {
    return setCallbackWithOptions(callback, {.enableFullTracking = enableFullTracking,
                                             .enableCorrVecOutputs = enableCorrVecOutputs,
                                             .intervalMs = kMinIntervalMs});
}

// This engine has no correlation vectors to give
ScopedAStatus GnssMeasurementInterface::setCallbackWithOptions(
        const std::shared_ptr<IGnssMeasurementCallback>& callback, const Options& options) {
    if (!callback) return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_INVALID_ARGUMENT);
    callback_.Set(callback);
    new_callback_ = true;
    engine_->SetMeasurements(MeasurementConfig{
            .interval_ms = static_cast<uint32_t>(std::max(options.intervalMs, kMinIntervalMs)),
            .full_tracking = options.enableFullTracking});
    return ScopedAStatus::ok();
}

ScopedAStatus GnssMeasurementInterface::close() {
    callback_.Clear();
    engine_->SetMeasurements(std::nullopt);
    return ScopedAStatus::ok();
}

void GnssMeasurementInterface::Report(const MeasurementReport& report, int64_t elapsed_ns) {
    if (new_callback_.exchange(false)) converter_.ForgetPhases();
    // Even if no one hears, for the clock's discontinuities
    const auto data = converter_.Convert(report, elapsed_ns);
    if (auto callback = callback_.Get()) callback->gnssMeasurementCb(data);
}

}  // namespace gts6lwifi::gnss
