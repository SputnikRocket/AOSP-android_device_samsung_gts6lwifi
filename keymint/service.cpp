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

#define LOG_TAG "gts6lwifi-keymint"

#include <chrono>
#include <memory>
#include <string>
#include <utility>

#include <AndroidKeyMintDevice.h>
#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "Gatekeeper.h"
#include "KeyMintDevice.h"
#include "SharedSecret.h"

using namespace std::chrono_literals;

namespace {

// On stock's efs partition, mounted read-only
constexpr char kFactoryKeys[] = "/mnt/vendor/efs/DAK";

template <typename Service, typename... Args>
void serve(Args&&... args) {
    const std::shared_ptr<Service> service =
            ndk::SharedRefBase::make<Service>(std::forward<Args>(args)...);
    const std::string instance = std::string(Service::descriptor) + "/default";
    CHECK_EQ(AServiceManager_addService(service->asBinder().get(), instance.c_str()), STATUS_OK)
            << "can't register " << instance;
}

}  // namespace

int main(int, char* argv[]) {
    android::base::InitLogging(argv, android::base::KernelLogger);

    // Android needs its keys to go on starting, so a binder call is to find
    // the application loaded
    const std::shared_ptr<gts6lwifi::skeymast::Skeymast> app =
            gts6lwifi::skeymast::Skeymast::create();
    if (!app->waitUntilReady(10s)) LOG(ERROR) << "skeymast doesn't answer";

    ABinderProcess_setThreadPoolMaxThreadCount(0);
    serve<gts6lwifi::KeyMintDevice>(
            app, gts6lwifi::keymint::CreateKeyMintDevice(gts6lwifi::keymint::SecurityLevel::SOFTWARE),
            gts6lwifi::FactoryKeys(kFactoryKeys));
    serve<gts6lwifi::SharedSecret>(app);
    serve<gts6lwifi::SecureClock>(app);
    serve<gts6lwifi::Gatekeeper>(app);
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // it never returns
}
