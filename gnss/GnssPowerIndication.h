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
#include <mutex>
#include <optional>

#include <aidl/android/hardware/gnss/BnGnssPowerIndication.h>
#include <android-base/thread_annotations.h>

#include "LocEngine.h"

namespace gts6lwifi::gnss {

// The energy that the GNSS engine uses. The modem only counts it as a whole,
// not for each mode of tracking.
class GnssPowerIndication : public aidl::android::hardware::gnss::BnGnssPowerIndication {
  public:
    explicit GnssPowerIndication(LocEngine* engine) : engine_(engine) {}

    ndk::ScopedAStatus setCallback(
            const std::shared_ptr<aidl::android::hardware::gnss::IGnssPowerIndicationCallback>&
                    callback) override;
    ndk::ScopedAStatus requestGnssPowerStats() override;

    // On the engine's thread
    void OnEnergy(std::optional<double> energy_mj, int64_t elapsed_ns);

  private:
    int32_t Capabilities() const REQUIRES(mutex_);

    LocEngine* const engine_;
    std::mutex mutex_;
    std::shared_ptr<aidl::android::hardware::gnss::IGnssPowerIndicationCallback> callback_
            GUARDED_BY(mutex_);
    // How many requests are to be answered
    int requests_ GUARDED_BY(mutex_) = 0;
    // The first reading. Android counts from the start of the system, the
    // modem from the tablet's first.
    std::optional<double> base_mj_ GUARDED_BY(mutex_);
};

}  // namespace gts6lwifi::gnss
