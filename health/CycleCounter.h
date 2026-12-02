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
#include <mutex>
#include <string>

namespace aidl::android::hardware::health::gts6lwifi {

// Counts the battery's charge cycles, which neither the fuel gauge's driver
// nor the charger's reports: the percents of the battery charged, added up,
// in hundreds. A cycle is the battery's capacity charged, all at once or in
// parts.
//
// The count is kept in a file, across reboots. It also counts what was
// charged while Android wasn't running (with the tablet off, or in charger
// mode, without /data): the rise of the level since the last one saved.
class CycleCounter {
  public:
    // |path| is the file, in a directory that has to exist
    explicit CycleCounter(std::string path);

    // Takes the battery's level, in percent, and whether it is charging, and
    // returns the charge cycles counted so far. Thread-safe.
    int update(int level, bool charging);

  private:
    bool load();
    bool save() const;

    std::mutex lock_;
    const std::string path_;
    bool loaded_ = false;
    bool updated_ = false;  // a level was taken since the file was loaded
    int64_t charged_ = 0;   // percent of the battery charged
    int level_ = 0;         // the level last counted from, 0 if none
};

}  // namespace aidl::android::hardware::health::gts6lwifi
