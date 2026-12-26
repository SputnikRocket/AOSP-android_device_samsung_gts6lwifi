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

#include "GnssPsds.h"

#include <aidl/android/hardware/gnss/IGnss.h>

namespace gts6lwifi::gnss {

using aidl::android::hardware::gnss::IGnss;
using aidl::android::hardware::gnss::IGnssPsdsCallback;
using aidl::android::hardware::gnss::PsdsType;
using ndk::ScopedAStatus;

ScopedAStatus GnssPsds::injectPsdsData(PsdsType psdsType, const std::vector<uint8_t>& psdsData) {
    if (psdsType != PsdsType::LONG_TERM || psdsData.empty()) {
        return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_INVALID_ARGUMENT);
    }
    engine_->InjectOrbits(psdsData);
    return ScopedAStatus::ok();
}

ScopedAStatus GnssPsds::setCallback(const std::shared_ptr<IGnssPsdsCallback>& callback) {
    std::lock_guard lock(mutex_);
    callback_ = callback;
    return ScopedAStatus::ok();
}

void GnssPsds::RequestDownload() {
    std::shared_ptr<IGnssPsdsCallback> callback;
    {
        std::lock_guard lock(mutex_);
        callback = callback_;
    }
    if (callback) callback->downloadRequestCb(PsdsType::LONG_TERM);
}

}  // namespace gts6lwifi::gnss
