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
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace gts6lwifi {

// Replaces a file in one step, so that it is either the old or the new one
// whenever the tablet stops
bool replaceFile(const std::string& path, std::span<const uint8_t> data);
std::optional<std::vector<uint8_t>> readFile(const std::string& path);

// A user's fingers, in a directory that Android makes and removes with the
// user. The application encrypts all of it but the number of failures.
class UserStorage {
  public:
    // A finger's number, from 1, is its ID for Android, too
    static constexpr uint32_t kMaxFingers = 4;

    explicit UserStorage(std::string directory) : mDirectory(std::move(directory)) {}

    const std::string& directory() const { return mDirectory; }

    std::vector<uint32_t> fingers() const;
    // The lowest number that isn't taken
    std::optional<uint32_t> freeFinger() const;
    // All templates, one after the other
    std::vector<uint8_t> templates() const;
    bool storeTemplate(uint32_t finger, std::span<const uint8_t> data) const;
    bool removeTemplate(uint32_t finger) const;

    // What the application binds the fingers to the user's password with
    std::vector<uint8_t> secureId() const;
    bool storeSecureId(std::span<const uint8_t> secureId) const;
    bool removeSecureId() const;

    // Fingers in a row that didn't match
    uint32_t failures() const;
    bool storeFailures(uint32_t failures) const;

  private:
    std::string templatePath(uint32_t finger) const;

    const std::string mDirectory;
};

}  // namespace gts6lwifi
