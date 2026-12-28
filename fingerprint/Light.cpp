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

#define LOG_TAG "gts6lwifi-fingerprint-light"

#include "Light.h"

#include <chrono>
#include <optional>
#include <thread>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/strings.h>

using namespace std::chrono_literals;

namespace gts6lwifi {

using ::android::base::ReadFileToString;
using ::android::base::Trim;
using ::android::base::WriteStringToFile;

namespace {

// The panel takes a new brightness for its next frame, and lights one line
// after the other
constexpr auto kPanelTime = 34ms;

std::optional<std::string> readNumber(const std::string& path) {
    std::string value;
    if (!ReadFileToString(path, &value)) {
        PLOG(ERROR) << "can't read " << path;
        return std::nullopt;
    }
    return Trim(value);
}

}  // namespace

void BacklightLight::turnOn() {
    {
        std::lock_guard lock(mMutex);
        if (!mNormal.empty()) return;
        const auto normal = readNumber(mDirectory + "/brightness");
        const auto maximum = readNumber(mDirectory + "/max_brightness");
        if (!normal || !maximum) return;
        if (!WriteStringToFile(*maximum, mDirectory + "/brightness")) {
            PLOG(ERROR) << "can't raise the brightness";
            return;
        }
        mNormal = *normal;
        mMaximum = *maximum;
    }
    std::this_thread::sleep_for(kPanelTime);
}

void BacklightLight::turnOff() {
    std::lock_guard lock(mMutex);
    if (mNormal.empty()) return;
    // The composer may have set another one meanwhile, which stays
    if (readNumber(mDirectory + "/brightness") == mMaximum &&
        !WriteStringToFile(mNormal, mDirectory + "/brightness")) {
        PLOG(ERROR) << "can't restore the brightness";
    }
    mNormal.clear();
    mMaximum.clear();
}

}  // namespace gts6lwifi
