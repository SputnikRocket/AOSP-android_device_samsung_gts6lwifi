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

#include "GnssBatching.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include <aidl/android/hardware/gnss/IGnss.h>

#include "Clocks.h"
#include "Conversions.h"

namespace gts6lwifi::gnss {

using aidl::android::hardware::gnss::GnssLocation;
using aidl::android::hardware::gnss::IGnss;
using aidl::android::hardware::gnss::IGnssBatchingCallback;
using ndk::ScopedAStatus;

namespace {

ScopedAStatus InvalidArgument() {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_INVALID_ARGUMENT);
}

}  // namespace

GnssBatching::GnssBatching(LocEngine* engine) : engine_(engine), callback_([this] { cleanup(); }) {}

ScopedAStatus GnssBatching::init(const std::shared_ptr<IGnssBatchingCallback>& callback) {
    if (!callback) return InvalidArgument();
    callback_.Set(callback);
    return ScopedAStatus::ok();
}

// The framework asks once, right after init(), and does without batching if
// it's told 0. The modem may only just have come up then.
ScopedAStatus GnssBatching::getBatchSize(int32_t* _aidl_return) {
    constexpr auto kTimeout = std::chrono::seconds(1);
    const auto deadline = std::chrono::steady_clock::now() + kTimeout;
    std::lock_guard lock(mutex_);
    while (!size_) {
        if (size_known_.wait_until(mutex_, deadline) == std::cv_status::timeout) break;
    }
    *_aidl_return = size_.value_or(0);
    return ScopedAStatus::ok();
}

ScopedAStatus GnssBatching::start(const Options& options) {
    if (options.periodNanos < 0 || !(options.minDistanceMeters >= 0)) return InvalidArgument();
    const int64_t period_ms = options.periodNanos / 1000000;
    engine_->SetBatching(BatchingConfig{
            .interval_ms = static_cast<uint32_t>(
                    std::clamp<int64_t>(period_ms, kDefaultIntervalMs, UINT32_MAX)),
            .min_distance_m = static_cast<uint32_t>(
                    std::min<double>(std::ceil(options.minDistanceMeters), UINT32_MAX)),
            .wake_when_full = (options.flags & WAKEUP_ON_FIFO_FULL) != 0,
    });
    return ScopedAStatus::ok();
}

ScopedAStatus GnssBatching::flush() {
    engine_->FlushBatch();
    return ScopedAStatus::ok();
}

ScopedAStatus GnssBatching::stop() {
    engine_->SetBatching(std::nullopt);
    return ScopedAStatus::ok();
}

ScopedAStatus GnssBatching::cleanup() {
    callback_.Clear();
    engine_->ClearBatch();
    return ScopedAStatus::ok();
}

void GnssBatching::SetSize(uint32_t positions) {
    {
        std::lock_guard lock(mutex_);
        size_ = positions;
    }
    size_known_.notify_all();
}

void GnssBatching::Report(const std::vector<PositionReport>& reports) {
    const auto callback = callback_.Get();
    if (!callback) return;
    const int64_t elapsed_ns = ElapsedNs();
    const int64_t now_ms = NowMs();
    std::vector<GnssLocation> locations;
    locations.reserve(reports.size());
    for (const PositionReport& report : reports) {
        const GnssLocation location = ToPastLocation(report, elapsed_ns, now_ms);
        if (location.gnssLocationFlags & GnssLocation::HAS_LAT_LONG) locations.push_back(location);
    }
    callback->gnssLocationBatchCb(locations);
}

}  // namespace gts6lwifi::gnss
