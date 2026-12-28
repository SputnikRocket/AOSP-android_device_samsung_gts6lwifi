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

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include <android-base/thread_annotations.h>

#include "Messages.h"
#include "TrustedApp.h"

namespace gts6lwifi::skeymast {

// The commands that are used here
enum Command : uint32_t {
    kAddEntropy = 0x1,
    kGenerateKey = 0x2,
    kGetCharacteristics = 0x3,
    kImportKey = 0x4,
    kExportKey = 0x5,
    kBegin = 0x8,
    kUpdate = 0x9,
    kFinish = 0xa,
    kAbort = 0xb,
    kAttestKey = 0xe,
    kConfigure = 0xf,
    kUpgradeKey = 0x10,
    kImportWrappedKey = 0x19,
    kGetHmacSharingParameters = 0x1a,
    kComputeSharedHmac = 0x1b,
    kVerifyAuthorization = 0x1c,
    kEnroll = 0x201,
    kVerify = 0x202,
};

// What the application binds keys to
struct SystemVersion {
    std::string buildType;
    uint32_t osVersion = 0;         // MMmmss
    uint32_t osPatchLevel = 0;      // YYYYMM
    uint32_t vendorPatchLevel = 0;  // YYYYMMDD

    // From the system properties
    static SystemVersion current();
};

// Samsung's application for keys and passwords. KeyMint, the secure clock and
// Gatekeeper share it.
class Skeymast {
  public:
    using Opener = std::function<std::unique_ptr<TrustedApp>()>;

    Skeymast(Opener opener, SystemVersion version);

    // The application as the kernel has it
    static std::shared_ptr<Skeymast> create();

    // Sends a command, and returns the response even if it has an error in it.
    // Nothing if the application can't be reached: it is then opened anew for
    // the next command.
    std::optional<Response> call(const Request& request) EXCLUDES(mLock);

    // Waits for the application to be loaded and to answer
    bool waitUntilReady(std::chrono::milliseconds timeout) EXCLUDES(mLock);

  private:
    std::optional<Response> exchange(const Request& request) REQUIRES(mLock);
    bool ensureReady() REQUIRES(mLock);

    const Opener mOpener;
    const SystemVersion mVersion;
    std::mutex mLock;
    std::unique_ptr<TrustedApp> mApp GUARDED_BY(mLock);
};

}  // namespace gts6lwifi::skeymast
