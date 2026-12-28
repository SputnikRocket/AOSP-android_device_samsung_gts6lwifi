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


#define LOG_TAG "usb-gts6lwifi"

#include "TypecPort.h"

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <system_error>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/strings.h>

namespace gts6lwifi::usb {

using ::android::base::ReadFileToString;
using ::android::base::Trim;
using ::android::base::WriteStringToFile;

namespace {

constexpr char kDataEnabled[] = "/usb_data_enabled";
constexpr char kCurrentLimit[] = "/input_current_limit";

// No limit, for the sm5705-usb supply
constexpr char kMaxCurrentUa[] = "3000000";

// What a source gives by default: USB's 500 mA, or by Battery Charging 1.2
// more, on a charging port, which is also what a sink may take
constexpr int kUsbMa = 500;
constexpr int kBatteryChargingMa = 1500;
// The most the tablet takes at 5 V
constexpr int kSinkMa = 3000;

// In an ID header VDO: the partner has alternate modes
constexpr uint32_t kModalOperation = 1u << 26;

std::optional<std::string> read(const std::string& path) {
    std::string content;
    if (!ReadFileToString(path, &content)) return std::nullopt;
    return Trim(content);
}

// The current one of the values in a file: "[host] device", or "host" alone
std::optional<std::string> readChoice(const std::string& path) {
    const auto content = read(path);
    if (!content) return std::nullopt;

    const size_t begin = content->find('[');
    const size_t end = content->find(']', begin);
    if (begin == std::string::npos || end == std::string::npos) return content;
    return content->substr(begin + 1, end - begin - 1);
}

std::optional<bool> readBool(const std::string& path) {
    const auto content = read(path);
    if (content == "1") return true;
    if (content == "0") return false;
    return std::nullopt;
}

uint32_t readHex(const std::string& path) {
    return strtoul(read(path).value_or("").c_str(), nullptr, 16);
}

int readInt(const std::string& path) {
    return atoi(read(path).value_or("").c_str());
}

bool write(const std::string& path, const std::string& value) {
    if (WriteStringToFile(value, path)) return true;
    PLOG(ERROR) << "Cannot write " << value << " to " << path;
    return false;
}

const char* toString(PortType type) {
    switch (type) {
        case PortType::DUAL:
            return "dual";
        case PortType::SOURCE:
            return "source";
        case PortType::SINK:
            return "sink";
    }
}

}  // namespace

TypecPort::TypecPort(const std::string& sysfs)
    : path_(sysfs + "/class/typec/" + kName),
      partner_path_(path_ + "-partner"),
      controller_path_(path_ + "/device"),
      controller_supply_path_(sysfs + "/class/power_supply/s2mm005-typec"),
      muic_path_(sysfs + "/class/power_supply/sm5705-usb/device"),
      supply_path_(sysfs + "/class/power_supply/sm5705-usb"),
      devices_path_(sysfs + "/bus/usb/devices") {}

bool TypecPort::connected() const {
    return access(partner_path_.c_str(), F_OK) == 0;
}

std::vector<PowerProfile> TypecPort::partnerSourceProfiles(PartnerType type) const {
    auto profiles = readPowerProfiles(partner_path_ + "/usb_power_delivery/source-capabilities");
    if (!profiles.empty()) return profiles;

    // The current that its Rp promises, unless there is a contract without
    // the capabilities: an older kernel
    const auto mode = read(path_ + "/power_operation_mode");
    if (!mode || *mode == "usb_power_delivery") return {};
    const bool charger = type == PartnerType::CDP || type == PartnerType::DCP;
    return rpProfiles(charger ? kBatteryChargingMa : kUsbMa,
                      *mode == "3.0A" ? 3000 : *mode == "1.5A" ? 1500 : 0);
}

std::optional<Identity> TypecPort::partnerIdentity() const {
    const std::string path = partner_path_ + "/identity";
    Identity identity;

    // 0 until the partner answered
    identity.idHeader = readHex(path + "/id_header");
    if (identity.idHeader == 0) return std::nullopt;
    identity.certStat = readHex(path + "/cert_stat");
    identity.product = readHex(path + "/product");
    for (const char* name : {"/product_type_vdo1", "/product_type_vdo2", "/product_type_vdo3"}) {
        const uint32_t vdo = readHex(path + name);
        if (vdo == 0) break;
        identity.productTypeVdos.push_back(vdo);
    }
    identity.pdRevision = read(partner_path_ + "/usb_power_delivery_revision").value_or("");
    return identity;
}

DisplayPort TypecPort::displayPort(const std::optional<Identity>& identity) const {
    const std::string path = controller_path_ + "/displayport";
    DisplayPort displayPort;

    displayPort.vdo = readHex(path + "/vdo");
    displayPort.hotPlug = readBool(path + "/hpd").value_or(false);

    // The one in use is in brackets
    const std::string pins = read(path + "/pin_assignment").value_or("");
    if (const size_t current = pins.find('['); current != std::string::npos) {
        displayPort.pins = pins[current + 1];
    }

    if (displayPort.pins) {
        displayPort.status = DisplayPortStatus::ENABLED;
    } else if (displayPort.vdo != 0) {
        displayPort.status = pins.empty() ? DisplayPortStatus::NOT_CAPABLE
                                          : DisplayPortStatus::CAPABLE;
    } else if (identity && !(identity->idHeader & kModalOperation)) {
        displayPort.status = DisplayPortStatus::NOT_CAPABLE;
    }
    return displayPort;
}

// The tablet has no other USB host: all of them are on the port
std::vector<UsbDevice> TypecPort::devices() const {
    std::vector<UsbDevice> devices;
    std::error_code error;
    std::filesystem::directory_iterator entry(devices_path_, error);

    while (!error && entry != std::filesystem::directory_iterator()) {
        // "1-1.2", but neither a root hub, "usb1", nor an interface, "1-1:1.0"
        const std::string name = entry->path().filename();
        if (name.find('-') != std::string::npos && name.find(':') == std::string::npos) {
            const std::string path = entry->path();
            const UsbDevice device = {path, readInt(path + "/busnum"), readInt(path + "/devnum")};
            // Without them, it is just gone
            if (device.bus && device.device) devices.push_back(device);
        }
        entry.increment(error);
    }

    std::sort(devices.begin(), devices.end(),
              [](const auto& a, const auto& b) { return a.path < b.path; });
    return devices;
}

PortState TypecPort::state() const {
    PortState state;

    state.moisture = readBool(controller_path_ + "/moisture_detected");
    if (const auto health = read(controller_supply_path_ + "/health")) {
        // Moisture reads as a failure, too
        state.badCable = *health == "Unspecified failure" && !state.moisture.value_or(false);
    }

    // Each driver turns off the lines it has
    const auto superSpeed = readBool(controller_path_ + kDataEnabled);
    const auto usb2 = readBool(muic_path_ + kDataEnabled);
    if (superSpeed && usb2) state.dataEnabled = *superSpeed || *usb2;

    if (const auto limit = read(supply_path_ + kCurrentLimit)) state.powerLimited = limit == "0";

    state.sinkProfiles = rpProfiles(kBatteryChargingMa, kSinkMa);
    for (const auto& profile : readPowerProfiles(path_ + "/usb_power_delivery/sink-capabilities")) {
        state.sinkProfiles.push_back(profile);
    }

    state.connected = connected();
    if (!state.connected) return state;

    state.source = readChoice(path_ + "/power_role") == "source";
    state.host = readChoice(path_ + "/data_role") == "host";
    state.canSwapRoles = read(partner_path_ + "/supports_usb_power_delivery") == "yes";

    const auto accessory = read(partner_path_ + "/accessory_mode");
    state.audioAccessory = accessory == "analog_audio";
    state.debugAccessory = accessory == "debug";

    const auto orientation = read(path_ + "/orientation");
    if (orientation == "normal") state.orientation = Orientation::NORMAL;
    if (orientation == "reverse") state.orientation = Orientation::REVERSE;

    if (!state.source) {
        const auto type = readChoice(supply_path_ + "/usb_type");
        if (type == "SDP") state.partnerType = PartnerType::SDP;
        if (type == "CDP") state.partnerType = PartnerType::CDP;
        if (type == "DCP") state.partnerType = PartnerType::DCP;
        // An accessory gives nothing
        if (!state.audioAccessory) {
            state.partnerSourceProfiles = partnerSourceProfiles(state.partnerType);
        }
    }
    state.partnerIdentity = partnerIdentity();
    state.displayPort = displayPort(state.partnerIdentity);
    if (state.host) state.devices = devices();
    return state;
}

bool TypecPort::setSource(bool source) const {
    return write(path_ + "/power_role", source ? "source" : "sink");
}

bool TypecPort::setHost(bool host) const {
    return write(path_ + "/data_role", host ? "host" : "device");
}

std::optional<PortType> TypecPort::type() const {
    const auto type = readChoice(path_ + "/port_type");
    for (const PortType candidate : {PortType::DUAL, PortType::SOURCE, PortType::SINK}) {
        if (type == toString(candidate)) return candidate;
    }
    return std::nullopt;
}

bool TypecPort::setType(PortType type) const {
    return write(path_ + "/port_type", toString(type));
}

bool TypecPort::setDataEnabled(bool enabled) const {
    const std::string value = enabled ? "1" : "0";
    // The SuperSpeed lines first, as on an attach and on a detach: the USB
    // controller, which the MUIC's driver starts again, needs its PHY. Both,
    // even if one fails: when in doubt, less data.
    const bool superSpeed = write(controller_path_ + kDataEnabled, value);
    const bool usb2 = write(muic_path_ + kDataEnabled, value);
    return superSpeed && usb2;
}

bool TypecPort::setPowerLimited(bool limited) const {
    return write(supply_path_ + kCurrentLimit, limited ? "0" : kMaxCurrentUa);
}

bool TypecPort::isPortEvent(std::string_view uevent) {
    bool powerSupply = false;
    bool ours = false;

    while (!uevent.empty()) {
        const std::string_view line = uevent.substr(0, uevent.find('\0'));
        uevent.remove_prefix(std::min(line.size() + 1, uevent.size()));

        // The port and its partner, DisplayPort's state, and the USB devices
        if (line == "SUBSYSTEM=typec" || line == "DRIVER=s2mm005" ||
            line == "DEVTYPE=usb_device") {
            return true;
        }
        if (line == "SUBSYSTEM=power_supply") powerSupply = true;
        if (line == "POWER_SUPPLY_NAME=s2mm005-typec" || line == "POWER_SUPPLY_NAME=sm5705-usb") {
            ours = true;
        }
    }
    return powerSupply && ours;
}

}  // namespace gts6lwifi::usb
