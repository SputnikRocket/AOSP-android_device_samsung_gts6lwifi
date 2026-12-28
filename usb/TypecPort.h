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
#include <string_view>
#include <vector>

#include "PowerProfiles.h"

namespace gts6lwifi::usb {

enum class Orientation { UNKNOWN, NORMAL, REVERSE };
enum class PartnerType { UNKNOWN, SDP, CDP, DCP };
enum class PortType { DUAL, SOURCE, SINK };
// Whether the partner takes DisplayPort, and whether the port now is
enum class DisplayPortStatus { UNKNOWN, NOT_CAPABLE, CAPABLE, ENABLED };

// Who a USB PD partner says it is
struct Identity {
    std::string pdRevision;  // "3.0"
    uint32_t idHeader = 0;
    uint32_t certStat = 0;
    uint32_t product = 0;
    std::vector<uint32_t> productTypeVdos;
};

struct DisplayPort {
    DisplayPortStatus status = DisplayPortStatus::UNKNOWN;
    // The partner's capabilities, 0 without
    uint32_t vdo = 0;
    // The pin assignment in use, A to F, 0 without
    char pins = 0;
    bool hotPlug = false;
};

// A USB device behind the port
struct UsbDevice {
    std::string path;
    int bus = 0;
    int device = 0;
};

// What the kernel says of the USB-C port and of what is plugged into it
struct PortState {
    bool connected = false;
    // The tablet's roles, while connected
    bool source = false;
    bool host = false;
    // The partner speaks USB PD, which role swaps take
    bool canSwapRoles = false;
    bool audioAccessory = false;
    bool debugAccessory = false;
    Orientation orientation = Orientation::UNKNOWN;
    // The kind of USB port or charger, while the tablet is the sink
    PartnerType partnerType = PartnerType::UNKNOWN;
    // Without a value, the kernel doesn't tell
    std::optional<bool> moisture;
    std::optional<bool> badCable;
    std::optional<bool> dataEnabled;
    // The tablet takes nothing from the port, on Android's request
    std::optional<bool> powerLimited;

    // What the tablet takes, and what the partner gives
    std::vector<PowerProfile> sinkProfiles;
    std::vector<PowerProfile> partnerSourceProfiles;
    std::optional<Identity> partnerIdentity;
    DisplayPort displayPort;
    std::vector<UsbDevice> devices;
};

// The tablet's one USB-C port, in sysfs: the kernel's Type-C class, and the
// drivers of the two chips behind the port, the S2MM005 (USB PD, the
// SuperSpeed lines) and the SM5705's MUIC (D+ and D-).
class TypecPort {
  public:
    static constexpr char kName[] = "port0";

    // |sysfs| is where sysfs is mounted
    explicit TypecPort(const std::string& sysfs = "/sys");

    // Its directory in the Type-C class, and the supply that charges from it
    const std::string& path() const { return path_; }
    const std::string& supplyPath() const { return supply_path_; }

    bool connected() const;
    PortState state() const;

    // Swaps a role with a USB PD partner; returns once that is done
    bool setSource(bool source) const;
    bool setHost(bool host) const;

    // The roles the port may take. A change detaches what is on the port.
    std::optional<PortType> type() const;
    bool setType(PortType type) const;

    // Turns USB data on or off, DisplayPort included; charging goes on
    bool setDataEnabled(bool enabled) const;

    // Has the tablet take no power from the port, whatever is on it, or again
    // all it can
    bool setPowerLimited(bool limited) const;

    // Whether a kernel uevent (its strings, each ended by a null) may be
    // about a change of the port's state
    static bool isPortEvent(std::string_view uevent);

  private:
    std::vector<PowerProfile> partnerSourceProfiles(PartnerType type) const;
    std::optional<Identity> partnerIdentity() const;
    DisplayPort displayPort(const std::optional<Identity>& identity) const;
    std::vector<UsbDevice> devices() const;

    const std::string path_;
    const std::string partner_path_;
    const std::string controller_path_;
    const std::string controller_supply_path_;
    const std::string muic_path_;
    const std::string supply_path_;
    const std::string devices_path_;
};

}  // namespace gts6lwifi::usb
