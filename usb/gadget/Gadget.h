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
#include <optional>
#include <string>
#include <vector>

namespace gts6lwifi::usb {

// What the tablet can be to a computer, or another USB host. The values are
// GadgetFunction's, of which any number go into one.
inline constexpr int64_t kAdb = 1 << 0;
inline constexpr int64_t kAccessory = 1 << 1;
inline constexpr int64_t kMtp = 1 << 2;
inline constexpr int64_t kMidi = 1 << 3;
inline constexpr int64_t kPtp = 1 << 4;
inline constexpr int64_t kUvc = 1 << 7;
// What aoad listens on for a host that wants accessory mode: it goes with any
// other function
inline constexpr int64_t kControl = 1 << 8;
inline constexpr int64_t kNcm = 1 << 10;

// The USB device the kernel makes of the tablet, in configfs.
// init.gts6lwifi.usb.rc sets it up, with every function; this links those
// that are in use into its one configuration, and binds it to the USB
// controller, which then shows it to the host.
class Gadget {
  public:
    // |configfs| is the gadget's directory, |functionfs| that of the
    // functions which userspace drives, |controllers| the kernel's USB device
    // controllers
    explicit Gadget(const std::string& configfs = "/config/usb_gadget/g1",
                    const std::string& functionfs = "/dev/usb-ffs",
                    const std::string& controllers = "/sys/class/udc");

    // Whether |functions| go together
    static bool isSupported(int64_t functions);

    // The control files of the functions that userspace drives, which it
    // writes their descriptors to
    std::vector<std::string> controlFiles() const;

    // The functions in the configuration
    int64_t functions() const;
    // Puts |functions| into the configuration, in place of what was there. The
    // host sees the device go, but not come back before bind().
    bool setFunctions(int64_t functions) const;
    // Takes one function out of the configuration
    bool removeFunction(int64_t function) const;

    // Whether userspace has described all of its functions, or just the one
    // |function|: the gadget can't be bound before
    bool ready() const;
    bool ready(int64_t function) const;

    // While the port is in host mode, the kernel has no device controller. It
    // binds a gadget that was bound before again by itself.
    bool hasController() const;
    bool bound() const;
    bool bind() const;
    bool unbind() const;

    // The speed that the host and the tablet agreed on, as the kernel puts it
    std::optional<std::string> speed() const;

  private:
    bool write(const std::string& file, const std::string& value) const;

    const std::string configfs_;
    const std::string functionfs_;
    const std::string controller_;
};

}  // namespace gts6lwifi::usb
