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

#include <cstdlib>
#include <string>

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "UsbGadget.h"

using gts6lwifi::usb::Gadget;
using gts6lwifi::usb::UsbGadget;

int main() {
    // The interface is oneway: the main thread is enough
    ABinderProcess_setThreadPoolMaxThreadCount(0);

    auto gadget = ndk::SharedRefBase::make<UsbGadget>(Gadget());
    CHECK(gadget->init());

    const std::string instance = std::string(UsbGadget::descriptor) + "/default";
    const binder_status_t status =
            AServiceManager_addService(gadget->asBinder().get(), instance.c_str());
    CHECK_EQ(status, STATUS_OK);

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // should not reach
}
