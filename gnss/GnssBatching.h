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

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <aidl/android/hardware/gnss/BnGnssBatching.h>
#include <android-base/thread_annotations.h>

#include "CallbackHolder.h"
#include "LocEngine.h"

namespace gts6lwifi::gnss {

class GnssBatching : public aidl::android::hardware::gnss::BnGnssBatching {
  public:
    explicit GnssBatching(LocEngine* engine);

    ndk::ScopedAStatus init(
            const std::shared_ptr<aidl::android::hardware::gnss::IGnssBatchingCallback>& callback)
            override;
    ndk::ScopedAStatus getBatchSize(int32_t* _aidl_return) override;
    ndk::ScopedAStatus start(const Options& options) override;
    ndk::ScopedAStatus flush() override;
    ndk::ScopedAStatus stop() override;
    ndk::ScopedAStatus cleanup() override;

    // On the engine's thread
    void SetSize(uint32_t positions) EXCLUDES(mutex_);
    void Report(const std::vector<PositionReport>& reports);

  private:
    LocEngine* const engine_;
    CallbackHolder<aidl::android::hardware::gnss::IGnssBatchingCallback> callback_;

    std::mutex mutex_;
    std::condition_variable_any size_known_;
    std::optional<uint32_t> size_ GUARDED_BY(mutex_);
};

}  // namespace gts6lwifi::gnss
