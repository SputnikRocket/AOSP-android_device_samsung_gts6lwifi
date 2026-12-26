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

#define LOG_TAG "gnss-gts6lwifi"

#include "GnssConfiguration.h"

#include <aidl/android/hardware/gnss/IGnss.h>
#include <android-base/logging.h>

#include "Conversions.h"

namespace gts6lwifi::gnss {

using aidl::android::hardware::gnss::BlocklistedSource;
using aidl::android::hardware::gnss::IGnss;
using ndk::ScopedAStatus;

// As stock does: what the engine can do without is applied, and it's only an
// error if that's none of it
ScopedAStatus GnssConfiguration::setBlocklist(const std::vector<BlocklistedSource>& blocklist) {
    SatelliteBlocklist satellites;
    bool any = blocklist.empty();
    for (const BlocklistedSource& source : blocklist) {
        if (satellites.Add({ToSystem(source.constellation), source.svid})) {
            any = true;
        } else {
            LOG(WARNING) << "The engine can't do without " << source.toString();
        }
    }
    if (!any) return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_INVALID_ARGUMENT);
    engine_->SetBlocklist(satellites);
    return ScopedAStatus::ok();
}

}  // namespace gts6lwifi::gnss
