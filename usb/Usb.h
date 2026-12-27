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

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <aidl/android/hardware/usb/BnUsb.h>
#include <aidl/android/hardware/usb/IUsbCallback.h>
#include <aidl/android/hardware/usb/PortStatus.h>
#include <android-base/thread_annotations.h>
#include <android-base/unique_fd.h>

#include "TypecPort.h"

namespace gts6lwifi::usb {

// The USB HAL, over the kernel's USB-C port (TypecPort). It tells the
// framework of the port's state as kernel uevents come, if it changed.
class Usb : public ::aidl::android::hardware::usb::BnUsb {
  public:
    using IUsbCallback = ::aidl::android::hardware::usb::IUsbCallback;
    using PortRole = ::aidl::android::hardware::usb::PortRole;
    using PortStatus = ::aidl::android::hardware::usb::PortStatus;
    using Status = ::aidl::android::hardware::usb::Status;

    explicit Usb(TypecPort port);

    // Starts to listen for the kernel's uevents; false if it can't
    bool init();

    ::ndk::ScopedAStatus setCallback(const std::shared_ptr<IUsbCallback>& callback) override;
    ::ndk::ScopedAStatus queryPortStatus(int64_t transactionId) override;
    ::ndk::ScopedAStatus queryStaticPortInformation(const std::string& portName,
                                                    int64_t transactionId) override;
    ::ndk::ScopedAStatus switchRole(const std::string& portName, const PortRole& role,
                                    int64_t transactionId) override;
    ::ndk::ScopedAStatus enableUsbData(const std::string& portName, bool enable,
                                       int64_t transactionId) override;
    ::ndk::ScopedAStatus resetUsbPort(const std::string& portName, int64_t transactionId) override;
    ::ndk::ScopedAStatus enableUsbDataWhileDocked(const std::string& portName,
                                                  int64_t transactionId) override;
    ::ndk::ScopedAStatus limitPowerTransfer(const std::string& portName, bool limit,
                                            int64_t transactionId) override;
    ::ndk::ScopedAStatus enableContaminantPresenceDetection(const std::string& portName,
                                                            bool enable,
                                                            int64_t transactionId) override;

  private:
    // Reads the port, and tells the framework if it changed, or anyway
    void updateStatus(bool force);
    // Gives the port both roles again once nothing is on it
    void restorePortType();
    Status switchMode(PortType type);
    std::shared_ptr<IUsbCallback> callback();
    void listen();

    const TypecPort port_;
    ::android::base::unique_fd uevents_;
    std::thread listener_;

    // Held as the port's type is switched, so that nothing switches it back
    std::mutex type_lock_;
    // USB data is off for a reset only, which isn't worth telling
    std::atomic<bool> resetting_ = false;

    std::mutex lock_;
    std::condition_variable changed_;
    std::shared_ptr<IUsbCallback> callback_ GUARDED_BY(lock_);
    // The status last told
    std::optional<PortStatus> status_ GUARDED_BY(lock_);
};

}  // namespace gts6lwifi::usb
