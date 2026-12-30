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

#include <aidl/android/hardware/gnss/BnGnssMeasurementInterface.h>

#include "CallbackHolder.h"
#include "Conversions.h"
#include "LocEngine.h"

namespace gts6lwifi::gnss {

class GnssMeasurementInterface : public aidl::android::hardware::gnss::BnGnssMeasurementInterface {
  public:
    explicit GnssMeasurementInterface(LocEngine* engine);

    ndk::ScopedAStatus setCallback(
            const std::shared_ptr<aidl::android::hardware::gnss::IGnssMeasurementCallback>&
                    callback,
            bool enableFullTracking, bool enableCorrVecOutputs) override;
    ndk::ScopedAStatus close() override;
    ndk::ScopedAStatus setCallbackWithOptions(
            const std::shared_ptr<aidl::android::hardware::gnss::IGnssMeasurementCallback>&
                    callback,
            const Options& options) override;

    // On the engine's thread, as are the two below
    void SetOrbit(const SatelliteOrbit& orbit) { converter_.SetOrbit(orbit); }
    void Report(const MeasurementReport& report, int64_t elapsed_ns);
    // For those that aren't reported
    void Skip(const MeasurementReport& report, int64_t elapsed_ns) {
        converter_.Skip(report, elapsed_ns);
    }

  private:
    LocEngine* const engine_;
    CallbackHolder<aidl::android::hardware::gnss::IGnssMeasurementCallback> callback_;
    std::atomic<bool> new_callback_ = false;
    MeasurementConverter converter_;
};

}  // namespace gts6lwifi::gnss
