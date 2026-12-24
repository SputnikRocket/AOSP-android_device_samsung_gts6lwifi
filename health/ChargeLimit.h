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
#include <string>

namespace aidl::android::hardware::health::gts6lwifi {

// Keeps the battery below a charge limit, as stock's "Protect battery"
// does: the charging stops at 85 %, and starts again once the level is
// back below 80 %. The charger driver holds the charging off while the
// port still powers the tablet (its charge_behaviour).
//
// Whether the limit is on is kept in a file, across reboots. Until /data
// is there (and in charger mode, without it), there is no limit.
class ChargeLimit {
  public:
    static constexpr int kStopLevel = 85;
    static constexpr int kResumeLevel = 80;

    // |behaviourPath| is the charger's charge_behaviour; |path| the file for
    // the setting, in a directory that has to exist
    ChargeLimit(std::string behaviourPath, std::string path);

    // Turns the limit on or off, and keeps the setting; false if it can't
    // be kept. Thread-safe.
    bool setEnabled(bool enabled);
    bool enabled();

    // Takes the battery's level, in percent, and whether the port powers
    // the tablet; holds the charging off, or lets it go, and returns
    // whether it is held off for the limit. Thread-safe.
    bool update(int level, bool plugged);
    // Whether the last update held it off. Thread-safe.
    bool held();

  private:
    bool loadLocked();
    bool writeBehaviourLocked(bool inhibit);

    std::mutex lock_;
    const std::string behaviour_path_;
    const std::string path_;
    bool loaded_ = false;
    bool enabled_ = false;
    bool held_ = false;            // charging held off for the limit
    std::optional<bool> written_;  // the charge_behaviour last written
    bool write_failed_ = false;    // logged once
};

}  // namespace aidl::android::hardware::health::gts6lwifi
