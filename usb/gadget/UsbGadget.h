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
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include <aidl/android/hardware/usb/gadget/BnUsbGadget.h>
#include <aidl/android/hardware/usb/gadget/IUsbGadgetCallback.h>
#include <aidl/android/hardware/usb/gadget/Status.h>
#include <android-base/thread_annotations.h>
#include <android-base/unique_fd.h>

#include "Gadget.h"

namespace gts6lwifi::usb {

// Android's USB gadget interface: which functions the tablet has for a host
class UsbGadget : public ::aidl::android::hardware::usb::gadget::BnUsbGadget {
  public:
    using IUsbGadgetCallback = ::aidl::android::hardware::usb::gadget::IUsbGadgetCallback;
    using Status = ::aidl::android::hardware::usb::gadget::Status;

    explicit UsbGadget(Gadget gadget);

    // Starts to listen for the functions' drivers and the kernel's uevents;
    // false if it can't
    bool init();

    ::ndk::ScopedAStatus setCurrentUsbFunctions(int64_t functions,
                                                const std::shared_ptr<IUsbGadgetCallback>& callback,
                                                int64_t timeoutMs, int64_t transactionId) override;
    ::ndk::ScopedAStatus getCurrentUsbFunctions(const std::shared_ptr<IUsbGadgetCallback>& callback,
                                                int64_t transactionId) override;
    ::ndk::ScopedAStatus getUsbSpeed(const std::shared_ptr<IUsbGadgetCallback>& callback,
                                     int64_t transactionId) override;
    ::ndk::ScopedAStatus reset(const std::shared_ptr<IUsbGadgetCallback>& callback,
                               int64_t transactionId) override;

  private:
    using Clock = std::chrono::steady_clock;

    Status setFunctions(int64_t functions, std::chrono::milliseconds timeout);
    // Whether the host sees the functions, or will as soon as the tablet is a
    // device again
    bool applied() const REQUIRES(lock_);
    // Has adbd wait while there is no controller
    void pauseAdb() REQUIRES(lock_);
    // Shows the gadget to the host, if it isn't yet and can be
    void update() REQUIRES(lock_);
    void listen();

    const Gadget gadget_;
    ::android::base::unique_fd control_files_;
    ::android::base::unique_fd uevents_;
    ::android::base::unique_fd wakeup_;
    std::thread listener_;

    std::mutex lock_;
    std::condition_variable bound_;
    // What Android asked for
    int64_t functions_ GUARDED_BY(lock_) = 0;
    // The gadget is off for the host to see it go
    bool paused_ GUARDED_BY(lock_) = false;
    // What adbd was told last
    std::optional<bool> adb_paused_ GUARDED_BY(lock_);
    // When to go on without the control function
    std::optional<Clock::time_point> control_deadline_ GUARDED_BY(lock_);
};

}  // namespace gts6lwifi::usb
