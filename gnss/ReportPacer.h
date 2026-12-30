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

#include <cstdint>
#include <optional>

namespace gts6lwifi::gnss {

/*
 * Picks those of the engine's reports that are due. A session's interval is
 * only for its positions: satellites and measurements come every second even if
 * it's longer.
 */
class ReportPacer {
  public:
    // The first report after this is due at once
    void SetInterval(uint32_t interval_ms) {
        interval_ns_ = interval_ms * int64_t{1'000'000};
        last_ns_.reset();
    }

    // For each report, with the time that it came
    bool IsDue(int64_t now_ns) {
        // Reports are never quite on time. With shorter intervals, all are due.
        constexpr int64_t kToleranceNs = 500'000'000;
        if (last_ns_ && now_ns - *last_ns_ < interval_ns_ - kToleranceNs &&
            interval_ns_ > kEngineIntervalNs) {
            return false;
        }
        last_ns_ = now_ns;
        return true;
    }

  private:
    static constexpr int64_t kEngineIntervalNs = 1'000'000'000;

    int64_t interval_ns_ = 0;
    std::optional<int64_t> last_ns_;
};

}  // namespace gts6lwifi::gnss
