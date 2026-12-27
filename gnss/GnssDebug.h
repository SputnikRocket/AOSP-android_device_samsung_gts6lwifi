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

#include <mutex>
#include <optional>
#include <vector>

#include <aidl/android/hardware/gnss/BnGnssDebug.h>
#include <aidl/android/hardware/gnss/GnssLocation.h>
#include <android-base/thread_annotations.h>

#include "LocProtocol.h"

namespace gts6lwifi::gnss {

// What the engine last reported, for bug reports
class GnssDebug : public aidl::android::hardware::gnss::BnGnssDebug {
  public:
    ndk::ScopedAStatus getDebugData(DebugData* _aidl_return) override;

    void SetLocation(const aidl::android::hardware::gnss::GnssLocation& location);
    void SetSatellites(const std::vector<SatelliteInfo>& satellites);

  private:
    std::mutex mutex_;
    std::optional<aidl::android::hardware::gnss::GnssLocation> location_ GUARDED_BY(mutex_);
    std::vector<SatelliteInfo> satellites_ GUARDED_BY(mutex_);
};

}  // namespace gts6lwifi::gnss
