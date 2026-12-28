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

#include "GnssPowerIndication.h"

#include <utility>

#include <aidl/android/hardware/gnss/IGnss.h>

#include "Conversions.h"

namespace gts6lwifi::gnss {

using aidl::android::hardware::gnss::GnssPowerStats;
using aidl::android::hardware::gnss::IGnss;
using aidl::android::hardware::gnss::IGnssPowerIndicationCallback;
using ndk::ScopedAStatus;

ScopedAStatus GnssPowerIndication::setCallback(
        const std::shared_ptr<IGnssPowerIndicationCallback>& callback) {
    if (!callback) return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_INVALID_ARGUMENT);
    int32_t capabilities;
    {
        std::lock_guard lock(mutex_);
        callback_ = callback;
        requests_ = 0;
        capabilities = Capabilities();
    }
    callback->setCapabilitiesCb(capabilities);
    return ScopedAStatus::ok();
}

ScopedAStatus GnssPowerIndication::requestGnssPowerStats() {
    {
        std::lock_guard lock(mutex_);
        requests_++;
    }
    engine_->ReadEnergy();
    return ScopedAStatus::ok();
}

void GnssPowerIndication::OnEnergy(std::optional<double> energy_mj, int64_t elapsed_ns) {
    std::shared_ptr<IGnssPowerIndicationCallback> callback;
    std::optional<int32_t> new_capabilities;
    GnssPowerStats stats;
    int requests;
    {
        std::lock_guard lock(mutex_);
        callback = callback_;
        // One reading does for all
        requests = std::exchange(requests_, 0);
        if (!energy_mj) return;
        // Less than before: the modem has started to count anew
        if (!base_mj_ || *energy_mj < *base_mj_) {
            const bool first = !base_mj_;
            base_mj_ = energy_mj;
            if (first) new_capabilities = Capabilities();
        }
        stats.elapsedRealtime = ToElapsedRealtime(elapsed_ns);
        stats.totalEnergyMilliJoule = *energy_mj - *base_mj_;
    }
    if (!callback) return;
    if (new_capabilities) callback->setCapabilitiesCb(*new_capabilities);
    while (requests-- > 0) callback->gnssPowerStatsCb(stats);
}

int32_t GnssPowerIndication::Capabilities() const {
    return base_mj_ ? IGnssPowerIndicationCallback::CAPABILITY_TOTAL : 0;
}

}  // namespace gts6lwifi::gnss
