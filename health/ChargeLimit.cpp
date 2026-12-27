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

#include "ChargeLimit.h"

#include <unistd.h>

#include <cerrno>
#include <utility>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/strings.h>

#include "StateFile.h"

namespace aidl::android::hardware::health::gts6lwifi {

using ::android::base::ReadFileToString;
using ::android::base::Trim;
using ::android::base::WriteStringToFile;

ChargeLimit::ChargeLimit(std::string behaviourPath, std::string path)
    : behaviour_path_(std::move(behaviourPath)), path_(std::move(path)) {}

bool ChargeLimit::setEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(lock_);

    if (!loadLocked()) return false;
    if (!WriteStateFile(path_, enabled ? "1\n" : "0\n")) {
        PLOG(ERROR) << "Cannot keep the charge limit setting in " << path_;
        return false;
    }
    if (enabled != enabled_) LOG(INFO) << "Charge limit " << (enabled ? "on" : "off");
    enabled_ = enabled;
    return true;
}

bool ChargeLimit::enabled() {
    std::lock_guard<std::mutex> lock(lock_);

    loadLocked();
    return enabled_;
}

bool ChargeLimit::update(int level, bool plugged) {
    std::lock_guard<std::mutex> lock(lock_);

    loadLocked();
    // 0 is also the level of a battery the fuel gauge has no reading for
    if (!enabled_ || !plugged || level < 1 || level > 100) {
        held_ = false;
    } else if (level >= kStopLevel) {
        held_ = true;
    } else if (level < kResumeLevel) {
        held_ = false;
    }
    writeBehaviourLocked(held_);
    return held_;
}

bool ChargeLimit::held() {
    std::lock_guard<std::mutex> lock(lock_);

    return held_;
}

// The setting, off unless the file says otherwise; false until /data is
// there
bool ChargeLimit::loadLocked() {
    if (loaded_) return true;

    std::string content;
    if (!ReadFileToString(path_, &content)) {
        if (errno != ENOENT) {
            PLOG(ERROR) << "Cannot read the charge limit setting from " << path_;
            return false;
        }
        // The directory, created by init with /data
        const std::string dir = path_.substr(0, path_.find_last_of('/'));
        if (access(dir.c_str(), W_OK)) return false;
        loaded_ = true;
        return true;
    }

    enabled_ = Trim(content) == "1";
    loaded_ = true;
    LOG(INFO) << "Charge limit " << (enabled_ ? "on" : "off");
    return true;
}

// Written when it changes, and once at first, whatever the charger had
bool ChargeLimit::writeBehaviourLocked(bool inhibit) {
    if (written_ == inhibit) return true;

    if (!WriteStringToFile(inhibit ? "inhibit-charge" : "auto", behaviour_path_)) {
        if (!write_failed_) PLOG(ERROR) << "Cannot write " << behaviour_path_;
        write_failed_ = true;
        return false;
    }
    if (written_.has_value()) {
        LOG(INFO) << (inhibit ? "Charging held off at the charge limit" : "Charging resumed");
    }
    written_ = inhibit;
    write_failed_ = false;
    return true;
}

}  // namespace aidl::android::hardware::health::gts6lwifi
