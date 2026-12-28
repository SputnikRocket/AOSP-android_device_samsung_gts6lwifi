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

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/strings.h>

namespace gts6lwifi::usb {

using ::android::base::ReadFileToString;
using ::android::base::Trim;
using ::android::base::WriteStringToFile;

namespace {

constexpr char kDataEnabled[] = "/usb_data_enabled";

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
      supply_path_(sysfs + "/class/power_supply/sm5705-usb") {}

bool TypecPort::connected() const {
    return access(partner_path_.c_str(), F_OK) == 0;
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
    }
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

bool TypecPort::isPortEvent(std::string_view uevent) {
    bool powerSupply = false;
    bool ours = false;

    while (!uevent.empty()) {
        const std::string_view line = uevent.substr(0, uevent.find('\0'));
        uevent.remove_prefix(std::min(line.size() + 1, uevent.size()));

        if (line == "SUBSYSTEM=typec") return true;
        if (line == "SUBSYSTEM=power_supply") powerSupply = true;
        if (line == "POWER_SUPPLY_NAME=s2mm005-typec" || line == "POWER_SUPPLY_NAME=sm5705-usb") {
            ours = true;
        }
    }
    return powerSupply && ours;
}

}  // namespace gts6lwifi::usb
