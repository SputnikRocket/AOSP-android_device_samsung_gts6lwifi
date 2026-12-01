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

#include "CycleCounter.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <utility>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/stringprintf.h>
#include <android-base/unique_fd.h>

namespace aidl::android::hardware::health::gts6lwifi {

using ::android::base::ReadFileToString;
using ::android::base::StringPrintf;
using ::android::base::unique_fd;
using ::android::base::WriteStringToFd;

CycleCounter::CycleCounter(std::string path) : path_(std::move(path)) {}

int CycleCounter::update(int level, bool charging) {
    std::lock_guard<std::mutex> lock(lock_);

    // Until /data is there, nothing is counted: what is charged meanwhile is
    // counted from the level saved
    if (!loaded_ && !load()) return 0;

    // 0 is also the level of a battery the fuel gauge has no reading for,
    // and the tablet shuts down before it
    if (level < 1 || level > 100) return charged_ / 100;

    const int64_t charged = charged_;
    const int previous = level_;
    if (level > level_) {
        // A rise while discharging is the gauge's rounding (a level going
        // back and forth): counted only while charging, or since the level
        // saved, before Android ran
        if (level_ > 0 && (charging || !updated_)) charged_ += level - level_;
        level_ = level;
    } else if (level < level_ && !charging) {
        // While charging, the level counted from stays the highest, so that
        // the same percent isn't counted twice
        level_ = level;
    }
    updated_ = true;

    if ((charged_ != charged || level_ != previous) && !save())
        PLOG(ERROR) << "Cannot save the charge cycles to " << path_;

    return charged_ / 100;
}

bool CycleCounter::load() {
    std::string content;
    if (!ReadFileToString(path_, &content)) {
        if (errno != ENOENT) {
            PLOG(ERROR) << "Cannot read the charge cycles from " << path_;
            return false;
        }

        // The directory, created by init with /data: until it is there, the
        // count can't be kept
        const std::string dir = path_.substr(0, path_.find_last_of('/'));
        if (access(dir.c_str(), W_OK)) return false;

        LOG(INFO) << "Counting charge cycles from 0, in " << path_;
        loaded_ = true;
        return true;
    }

    long long charged;
    int level;
    if (sscanf(content.c_str(), "%lld %d", &charged, &level) != 2 || charged < 0 || level < 0 ||
        level > 100) {
        LOG(ERROR) << "Invalid charge cycles in " << path_ << ", counting from 0";
    } else {
        charged_ = charged;
        level_ = level;
        LOG(INFO) << "Charge cycles: " << charged_ / 100 << " (" << charged_
                  << " percent charged), last level " << level_;
    }
    loaded_ = true;
    return true;
}

// Replaces the file, so that a power cut leaves either the old count or the
// new one
bool CycleCounter::save() const {
    const std::string temp = path_ + ".tmp";
    unique_fd fd(TEMP_FAILURE_RETRY(
            open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)));
    if (fd < 0) return false;

    const std::string content = StringPrintf("%lld %d\n", static_cast<long long>(charged_), level_);
    if (!WriteStringToFd(content, fd) || fsync(fd)) return false;
    fd.reset();

    return rename(temp.c_str(), path_.c_str()) == 0;
}

}  // namespace aidl::android::hardware::health::gts6lwifi
