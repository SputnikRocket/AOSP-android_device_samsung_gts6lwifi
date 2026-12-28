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
#include <string>
#include <vector>

#include <aidl/android/hardware/gnss/visibility_control/BnGnssVisibilityControl.h>

#include "LocEngine.h"

namespace gts6lwifi::gnss {

/*
 * Whether others than Android may get positions from the modem. On this tablet
 * no one should ask, as it has no mobile network. But that's up to the modem's
 * firmware, so it's told to refuse, unless the user allowed it to an app that
 * stands for them.
 */
class GnssVisibilityControl
    : public aidl::android::hardware::gnss::visibility_control::BnGnssVisibilityControl {
  public:
    explicit GnssVisibilityControl(LocEngine* engine) : engine_(engine) {}

    ndk::ScopedAStatus enableNfwLocationAccess(const std::vector<std::string>& proxyApps) override {
        engine_->SetNetworkAccess(!proxyApps.empty());
        return ndk::ScopedAStatus::ok();
    }

    // Nothing is ever reported: see above
    ndk::ScopedAStatus
    setCallback(const std::shared_ptr<
                aidl::android::hardware::gnss::visibility_control::IGnssVisibilityControlCallback>&)
            override {
        return ndk::ScopedAStatus::ok();
    }

  private:
    LocEngine* const engine_;
};

}  // namespace gts6lwifi::gnss
