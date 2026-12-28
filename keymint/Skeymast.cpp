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

#define LOG_TAG "gts6lwifi-skeymast"

#include "Skeymast.h"

#include <unistd.h>

#include <charconv>
#include <string_view>
#include <thread>
#include <utility>

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <hardware/keymaster_defs.h>

namespace gts6lwifi::skeymast {

using ::android::base::GetProperty;

namespace {

// Each of a command and its response, as in stock's libraries
constexpr size_t kKeymasterMessageSize = 0x19080;
constexpr size_t kGatekeeperMessageSize = 0x2080;

// Samsung's own tags for the versions, which go along with keymaster's
constexpr uint32_t kTagSamsungOsVersion = KM_UINT | 805;
constexpr uint32_t kTagSamsungOsPatchLevel = KM_UINT | 806;
constexpr uint32_t kTagSamsungVendorPatchLevel = KM_UINT | 818;

constexpr size_t messageSize(uint32_t command) {
    return command >= kEnroll ? kGatekeeperMessageSize : kKeymasterMessageSize;
}

// The first digits of the string, without the dashes between them: 2026-12-05
// is 20261205, or 202612 for 6 of them
uint32_t dateDigits(std::string_view date, size_t digits) {
    std::string number;
    for (char c : date) {
        if (c != '-' && number.size() < digits) number += c;
    }
    uint32_t value = 0;
    auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), value);
    return error == std::errc() && end == number.data() + digits ? value : 0;
}

// "17" is 170000, "8.1.0" 80100
uint32_t versionNumber(std::string_view release) {
    uint32_t version = 0;
    for (int i = 0; i < 3; i++) {
        uint32_t part = 0;
        auto [end, error] = std::from_chars(release.data(), release.data() + release.size(), part);
        if (error != std::errc() || part > 99) part = 0;
        version = version * 100 + part;
        const size_t dot = release.find('.');
        release = dot == std::string_view::npos ? std::string_view() : release.substr(dot + 1);
    }
    return version;
}

}  // namespace

SystemVersion SystemVersion::current() {
    return {
            .buildType = GetProperty("ro.build.type", ""),
            .osVersion = versionNumber(GetProperty("ro.build.version.release", "")),
            .osPatchLevel = dateDigits(GetProperty("ro.build.version.security_patch", ""), 6),
            .vendorPatchLevel = dateDigits(GetProperty("ro.vendor.build.security_patch", ""), 8),
    };
}

Skeymast::Skeymast(Opener opener, SystemVersion version)
    : mOpener(std::move(opener)), mVersion(std::move(version)) {}

std::shared_ptr<Skeymast> Skeymast::create() {
    return std::make_shared<Skeymast>(
            [] { return QseecomApp::open("skeymast", 2 * kKeymasterMessageSize); },
            SystemVersion::current());
}

std::optional<Response> Skeymast::exchange(const Request& request) {
    const uint32_t pid = static_cast<uint32_t>(getpid());
    const size_t size = messageSize(request.command);
    std::span<uint8_t> memory = mApp->command(size);
    if (!encode(request, pid, memory)) {
        // Too long, which isn't the application's fault
        mApp->clear();
        Response response;
        response.error = KM_ERROR_INVALID_INPUT_LENGTH;
        return response;
    }

    std::span<const uint8_t> answer = mApp->send(size);
    std::optional<Response> response;
    if (!answer.empty()) response = decode(answer, request.command, pid);
    mApp->clear();
    if (!response) {
        LOG(ERROR) << "no answer to command " << request.command;
        mApp.reset();
    }
    return response;
}

bool Skeymast::ensureReady() {
    if (mApp) return true;
    mApp = mOpener();
    if (!mApp) return false;

    // It refuses all other commands until it knows the versions
    const Request::Data buildType(reinterpret_cast<const uint8_t*>(mVersion.buildType.data()),
                                  mVersion.buildType.size());
    std::optional<Response> response = exchange({
            .command = kConfigure,
            .bin0 = buildType,
            .params = Params{
                    Param::of(kTagSamsungOsVersion, mVersion.osVersion),
                    Param::of(KM_TAG_OS_VERSION, mVersion.osVersion),
                    Param::of(kTagSamsungOsPatchLevel, mVersion.osPatchLevel),
                    Param::of(KM_TAG_OS_PATCHLEVEL, mVersion.osPatchLevel),
                    Param::of(kTagSamsungVendorPatchLevel, mVersion.vendorPatchLevel),
                    Param::of(KM_TAG_VENDOR_PATCHLEVEL, mVersion.vendorPatchLevel),
            },
    });
    if (!response || response->error) {
        if (response) LOG(ERROR) << "configuring failed: " << response->error;
        mApp.reset();
        return false;
    }
    return true;
}

std::optional<Response> Skeymast::call(const Request& request) {
    std::lock_guard lock(mLock);
    if (!ensureReady()) {
        PLOG(ERROR) << "can't open the application";
        return std::nullopt;
    }
    return exchange(request);
}

bool Skeymast::waitUntilReady(std::chrono::milliseconds timeout) {
    constexpr auto kInterval = std::chrono::milliseconds(100);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
        {
            std::lock_guard lock(mLock);
            if (ensureReady()) return true;
        }
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(kInterval);
    }
}

}  // namespace gts6lwifi::skeymast
