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

#define LOG_TAG "usb-gadget-gts6lwifi"

#include "UsbGadget.h"

#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

#include <aidl/android/hardware/usb/gadget/GadgetFunction.h>
#include <aidl/android/hardware/usb/gadget/UsbSpeed.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <cutils/uevent.h>

using namespace std::chrono_literals;

namespace gts6lwifi::usb {

using ::aidl::android::hardware::usb::gadget::GadgetFunction;
using ::aidl::android::hardware::usb::gadget::UsbSpeed;
using ::ndk::ScopedAStatus;

namespace {

static_assert(kAdb == GadgetFunction::ADB && kAccessory == GadgetFunction::ACCESSORY &&
              kMtp == GadgetFunction::MTP && kMidi == GadgetFunction::MIDI &&
              kPtp == GadgetFunction::PTP && kUvc == GadgetFunction::UVC &&
              kControl == GadgetFunction::CTRL && kNcm == GadgetFunction::NCM);

// For the host to see the tablet go, and for adbd to notice, too: it then
// writes its descriptors anew
constexpr auto kDisconnectTime = 500ms;
// For aoad to write its descriptors after a start. adb shouldn't be lost with
// it.
constexpr auto kControlTimeout = 5s;

// init copies it to adbd's sys.usb.adb.disabled
constexpr char kAdbDisabledProperty[] = "vendor.sys.usb.adb.disabled";

constexpr int kUeventBufferSize = 64 * 1024;
constexpr size_t kEventSize = 4096;

void check(const ScopedAStatus& status, const char* call) {
    if (!status.isOk()) LOG(ERROR) << call << ": " << status.getDescription();
}

UsbSpeed toUsbSpeed(const std::string& speed) {
    if (speed == "low-speed") return UsbSpeed::LOWSPEED;
    if (speed == "full-speed") return UsbSpeed::FULLSPEED;
    if (speed == "high-speed") return UsbSpeed::HIGHSPEED;
    if (speed == "super-speed") return UsbSpeed::SUPERSPEED;
    if (speed == "super-speed-plus") return UsbSpeed::SUPERSPEED_10Gb;
    return UsbSpeed::UNKNOWN;
}

// Whether a kernel uevent (its strings, each ended by a null) is about the
// USB device controller, which goes and comes with the port's data role
bool isControllerEvent(std::string_view uevent) {
    using namespace std::string_view_literals;
    return uevent.find("\0SUBSYSTEM=udc\0"sv) != std::string_view::npos;
}

}  // namespace

UsbGadget::UsbGadget(Gadget gadget) : gadget_(std::move(gadget)) {
    // What is there if this service was restarted
    functions_ = gadget_.functions();
}

bool UsbGadget::init() {
    wakeup_.reset(eventfd(0, EFD_CLOEXEC));
    control_files_.reset(inotify_init1(IN_CLOEXEC));
    uevents_.reset(uevent_open_socket(kUeventBufferSize, true));
    if (!wakeup_.ok() || !control_files_.ok() || !uevents_.ok()) {
        PLOG(ERROR) << "Cannot listen for events";
        return false;
    }
    for (const std::string& file : gadget_.controlFiles()) {
        if (inotify_add_watch(control_files_.get(), file.c_str(), IN_MODIFY) < 0) {
            PLOG(ERROR) << "Cannot watch " << file;
        }
    }
    listener_ = std::thread(&UsbGadget::listen, this);
    return true;
}

void UsbGadget::listen() {
    std::array<pollfd, 3> fds = {{{control_files_.get(), POLLIN, 0},
                                  {uevents_.get(), POLLIN, 0},
                                  {wakeup_.get(), POLLIN, 0}}};
    alignas(inotify_event) std::array<char, kEventSize> buffer;

    while (true) {
        int timeout = -1;
        {
            std::lock_guard lock(lock_);
            update();
            if (control_deadline_) {
                const auto left = std::chrono::ceil<std::chrono::milliseconds>(*control_deadline_ -
                                                                               Clock::now());
                timeout = std::max<int>(left.count(), 0);
            }
        }

        // The uevents are many, and few are about the controller
        bool relevant = false;
        while (!relevant) {
            const int count = TEMP_FAILURE_RETRY(poll(fds.data(), fds.size(), timeout));
            if (count < 0) PLOG(FATAL) << "Cannot wait for events";
            relevant = count == 0;
            if (fds[0].revents) {
                // The kernel has the descriptors once the write that this
                // tells of is done
                if (read(fds[0].fd, buffer.data(), buffer.size()) < 0) {
                    PLOG(FATAL) << "Cannot read the control files' events";
                }
                relevant = true;
            }
            if (fds[1].revents) {
                const ssize_t size =
                        uevent_kernel_multicast_recv(fds[1].fd, buffer.data(), buffer.size());
                // Some may be lost (ENOBUFS)
                relevant |= size < 0 || isControllerEvent({buffer.data(), size_t(size)});
            }
            if (fds[2].revents) {
                uint64_t value;
                if (read(fds[2].fd, &value, sizeof(value)) < 0) PLOG(FATAL) << "Cannot wake up";
                relevant = true;
            }
        }
    }
}

bool UsbGadget::applied() const {
    return functions_ != 0 && gadget_.functions() == functions_ &&
           (gadget_.bound() || !gadget_.hasController());
}

void UsbGadget::pauseAdb() {
    // While the port is a host's, no gadget can be bound. adbd would write its
    // descriptors again each second.
    const bool paused = !gadget_.hasController();
    if (adb_paused_ == paused) return;
    if (!::android::base::SetProperty(kAdbDisabledProperty, paused ? "1" : "0")) {
        LOG(ERROR) << "Cannot set " << kAdbDisabledProperty;
        return;
    }
    adb_paused_ = paused;
}

void UsbGadget::update() {
    pauseAdb();
    if (functions_ == 0 || paused_ || gadget_.bound()) return;

    if (control_deadline_) {
        if (gadget_.ready(kControl)) {
            control_deadline_.reset();
        } else if (Clock::now() >= *control_deadline_) {
            LOG(ERROR) << "No accessory mode: aoad isn't there";
            control_deadline_.reset();
            gadget_.removeFunction(kControl);
        }
    }

    if (!gadget_.hasController() || !gadget_.ready() || !gadget_.bind()) return;
    LOG(INFO) << "On with functions 0x" << std::hex << gadget_.functions();
    bound_.notify_all();
}

UsbGadget::Status UsbGadget::setFunctions(int64_t functions, std::chrono::milliseconds timeout) {
    std::unique_lock lock(lock_);
    ::android::base::ScopedLockAssertion assertion(lock_);

    control_deadline_.reset();
    const bool was_bound = gadget_.bound();
    if (!Gadget::isSupported(functions)) {
        // Android's request with nothing else, too
        functions_ = 0;
        const bool off = gadget_.setFunctions(0);
        if ((functions & ~kControl) != 0) return Status::CONFIGURATION_NOT_SUPPORTED;
        return off ? Status::SUCCESS : Status::ERROR;
    }

    functions_ = functions;
    if (!gadget_.setFunctions(functions)) {
        functions_ = 0;
        gadget_.setFunctions(0);
        return Status::ERROR;
    }

    if (was_bound) {
        paused_ = true;
        lock.unlock();
        std::this_thread::sleep_for(kDisconnectTime);
        lock.lock();
        paused_ = false;
    }
    if (functions & kControl) control_deadline_ = Clock::now() + kControlTimeout;
    // It goes on from here, also after this returns
    const uint64_t value = 1;
    if (write(wakeup_.get(), &value, sizeof(value)) < 0) PLOG(FATAL) << "Cannot wake the listener";

    bound_.wait_for(lock, timeout, [this]() REQUIRES(lock_) { return applied(); });
    return applied() ? Status::SUCCESS : Status::ERROR;
}

ScopedAStatus UsbGadget::setCurrentUsbFunctions(int64_t functions,
                                                const std::shared_ptr<IUsbGadgetCallback>& callback,
                                                int64_t timeoutMs, int64_t transactionId) {
    // usbd, which sets the first functions after a start, doesn't wait
    const Status status = setFunctions(
            functions, std::chrono::milliseconds(callback ? std::max<int64_t>(timeoutMs, 0) : 0));
    if (callback) {
        check(callback->setCurrentUsbFunctionsCb(functions, status, transactionId),
              "setCurrentUsbFunctionsCb");
    }
    return ScopedAStatus::ok();
}

ScopedAStatus UsbGadget::getCurrentUsbFunctions(const std::shared_ptr<IUsbGadgetCallback>& callback,
                                                int64_t transactionId) {
    if (!callback) return ScopedAStatus::fromExceptionCode(EX_NULL_POINTER);

    int64_t functions;
    Status status;
    {
        std::lock_guard lock(lock_);
        functions = functions_;
        status = applied() ? Status::FUNCTIONS_APPLIED : Status::FUNCTIONS_NOT_APPLIED;
    }
    check(callback->getCurrentUsbFunctionsCb(functions, status, transactionId),
          "getCurrentUsbFunctionsCb");
    return ScopedAStatus::ok();
}

ScopedAStatus UsbGadget::getUsbSpeed(const std::shared_ptr<IUsbGadgetCallback>& callback,
                                     int64_t transactionId) {
    if (!callback) return ScopedAStatus::fromExceptionCode(EX_NULL_POINTER);

    check(callback->getUsbSpeedCb(toUsbSpeed(gadget_.speed().value_or("")), transactionId),
          "getUsbSpeedCb");
    return ScopedAStatus::ok();
}

ScopedAStatus UsbGadget::reset(const std::shared_ptr<IUsbGadgetCallback>& callback,
                               int64_t transactionId) {
    int64_t functions;
    {
        std::lock_guard lock(lock_);
        functions = functions_;
    }
    // A stuck function gets its descriptors read anew that way, too
    const Status status = functions == 0 ? Status::ERROR : setFunctions(functions, 2s);
    if (callback) check(callback->resetCb(status, transactionId), "resetCb");
    return ScopedAStatus::ok();
}

}  // namespace gts6lwifi::usb
