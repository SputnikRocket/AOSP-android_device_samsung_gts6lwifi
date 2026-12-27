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
#include <vector>

#include <aidl/android/hardware/gnss/BnGnssPsds.h>
#include <android-base/thread_annotations.h>

#include "LocEngine.h"

namespace gts6lwifi::gnss {

// Predicted orbits, for a faster first fix: Qualcomm's XTRA files, which the
// framework downloads (gps_debug.conf says from where)
class GnssPsds : public aidl::android::hardware::gnss::BnGnssPsds {
  public:
    explicit GnssPsds(LocEngine* engine) : engine_(engine) {}

    ndk::ScopedAStatus injectPsdsData(aidl::android::hardware::gnss::PsdsType psdsType,
                                      const std::vector<uint8_t>& psdsData) override;
    ndk::ScopedAStatus setCallback(
            const std::shared_ptr<aidl::android::hardware::gnss::IGnssPsdsCallback>& callback)
            override;

    void RequestDownload();

  private:
    LocEngine* const engine_;
    std::mutex mutex_;
    std::shared_ptr<aidl::android::hardware::gnss::IGnssPsdsCallback> callback_ GUARDED_BY(mutex_);
};

}  // namespace gts6lwifi::gnss
