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

#define LOG_TAG "gts6lwifi-fingerprint-storage"

#include "Storage.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <limits>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>

namespace gts6lwifi {

using ::android::base::ParseUint;
using ::android::base::ReadFileToString;
using ::android::base::Trim;
using ::android::base::unique_fd;
using ::android::base::WriteFully;

namespace {

bool removeFile(const std::string& path) {
    if (unlink(path.c_str()) == 0 || errno == ENOENT) return true;
    PLOG(ERROR) << "can't remove " << path;
    return false;
}

}  // namespace

bool replaceFile(const std::string& path, std::span<const uint8_t> data) {
    const std::string temporary = path + ".new";
    unique_fd file(TEMP_FAILURE_RETRY(
            open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600)));
    if (!file.ok() || !WriteFully(file, data.data(), data.size()) || fsync(file.get()) != 0 ||
        rename(temporary.c_str(), path.c_str()) != 0) {
        PLOG(ERROR) << "can't write " << path;
        removeFile(temporary);
        return false;
    }
    return true;
}

std::optional<std::vector<uint8_t>> readFile(const std::string& path) {
    std::string data;
    if (!ReadFileToString(path, &data)) {
        if (errno != ENOENT) PLOG(ERROR) << "can't read " << path;
        return std::nullopt;
    }
    return std::vector<uint8_t>(data.begin(), data.end());
}

std::string UserStorage::templatePath(uint32_t finger) const {
    return mDirectory + "/template_" + std::to_string(finger);
}

std::vector<uint32_t> UserStorage::fingers() const {
    std::vector<uint32_t> fingers;
    for (uint32_t finger = 1; finger <= kMaxFingers; finger++) {
        if (access(templatePath(finger).c_str(), F_OK) == 0) fingers.push_back(finger);
    }
    return fingers;
}

std::optional<uint32_t> UserStorage::freeFinger() const {
    const std::vector<uint32_t> taken = fingers();
    for (uint32_t finger = 1; finger <= kMaxFingers; finger++) {
        if (std::ranges::find(taken, finger) == taken.end()) return finger;
    }
    return std::nullopt;
}

std::vector<uint8_t> UserStorage::templates() const {
    std::vector<uint8_t> templates;
    for (uint32_t finger : fingers()) {
        const auto data = readFile(templatePath(finger));
        if (data) templates.insert(templates.end(), data->begin(), data->end());
    }
    return templates;
}

bool UserStorage::storeTemplate(uint32_t finger, std::span<const uint8_t> data) const {
    return replaceFile(templatePath(finger), data);
}

bool UserStorage::removeTemplate(uint32_t finger) const {
    return removeFile(templatePath(finger));
}

std::vector<uint8_t> UserStorage::secureId() const {
    return readFile(mDirectory + "/secure_id").value_or(std::vector<uint8_t>());
}

bool UserStorage::storeSecureId(std::span<const uint8_t> secureId) const {
    return replaceFile(mDirectory + "/secure_id", secureId);
}

bool UserStorage::removeSecureId() const {
    return removeFile(mDirectory + "/secure_id");
}

uint32_t UserStorage::failures() const {
    const std::string path = mDirectory + "/failures";
    std::string text;
    if (!ReadFileToString(path, &text)) {
        if (errno == ENOENT) return 0;
        PLOG(ERROR) << "can't read " << path;
    }
    // A file that can't be read is no reason to give more attempts
    uint32_t failures;
    return ParseUint(Trim(text), &failures) ? failures : std::numeric_limits<uint32_t>::max();
}

bool UserStorage::storeFailures(uint32_t failures) const {
    const std::string text = std::to_string(failures);
    return replaceFile(mDirectory + "/failures",
                       {reinterpret_cast<const uint8_t*>(text.data()), text.size()});
}

}  // namespace gts6lwifi
