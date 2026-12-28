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

#include "Usb.h"

#include <cerrno>
#include <chrono>
#include <string_view>
#include <utility>
#include <vector>

#include <android-base/logging.h>
#include <cutils/uevent.h>

namespace gts6lwifi::usb {

using namespace std::chrono_literals;

using ::aidl::android::hardware::usb::AltModeCommonData;
using ::aidl::android::hardware::usb::AltModeData;
using ::aidl::android::hardware::usb::Bc12Type;
using ::aidl::android::hardware::usb::Capability;
using ::aidl::android::hardware::usb::ComplianceWarning;
using ::aidl::android::hardware::usb::ConnectorType;
using ::aidl::android::hardware::usb::ContaminantDetectionStatus;
using ::aidl::android::hardware::usb::ContaminantProtectionMode;
using ::aidl::android::hardware::usb::ContaminantProtectionStatus;
using ::aidl::android::hardware::usb::DisplayLinkSpeed;
using ::aidl::android::hardware::usb::DisplayPortAltModePinAssignment;
using ::aidl::android::hardware::usb::DisplayPortAltModeStatus;
using ::aidl::android::hardware::usb::HorizontalPosition;
using ::aidl::android::hardware::usb::Panel;
using ::aidl::android::hardware::usb::PeripheralIdentity;
using ::aidl::android::hardware::usb::PlugOrientation;
using ::aidl::android::hardware::usb::PortDataRole;
using ::aidl::android::hardware::usb::PortMode;
using ::aidl::android::hardware::usb::PortPartnerStatus;
using ::aidl::android::hardware::usb::PortPowerRole;
using ::aidl::android::hardware::usb::PowerBrickStatus;
using ::aidl::android::hardware::usb::PowerProfileMatchResult;
using ::aidl::android::hardware::usb::StaticPortInformation;
using ::aidl::android::hardware::usb::TypecDefault;
using ::aidl::android::hardware::usb::UsbDataStatus;
using ::aidl::android::hardware::usb::UsbDeviceRef;
using ::aidl::android::hardware::usb::UsbPdBattery;
using ::aidl::android::hardware::usb::UsbPdFixed;
using ::aidl::android::hardware::usb::UsbPdRev;
using ::aidl::android::hardware::usb::UsbPdSprAvs;
using ::aidl::android::hardware::usb::UsbPdSprPps;
using ::aidl::android::hardware::usb::UsbPdVariable;
using ::aidl::android::hardware::usb::UsbSpeed;
using ::aidl::android::hardware::usb::VerticalPosition;
using ::ndk::ScopedAStatus;

namespace {

// PowerProfile is also the name of the plain structure it is made from
using AidlPowerProfile = ::aidl::android::hardware::usb::PowerProfile;
using DisplayPortData = AltModeData::DisplayPortAltModeData;

// For the partner to come back after the port's type was switched
constexpr auto kPartnerTimeout = 8s;
// Long enough for a host to see the tablet go
constexpr auto kResetTime = 500ms;

constexpr int kUeventBufferSize = 64 * 1024;
constexpr size_t kUeventSize = 4096;

constexpr char kUsbController[] = "/sys/class/udc/a600000.usb";
// The one port of each of its two root hubs, for USB 2 and USB 3
constexpr char kUsb2HostPort[] = "/sys/bus/usb/devices/1-1";
constexpr char kUsb3HostPort[] = "/sys/bus/usb/devices/2-1";
// The display driver's: simpledrm was card 0
constexpr char kDisplayConnector[] = "/sys/class/drm/card1-DP-1";

void check(const ScopedAStatus& status, const char* call) {
    if (!status.isOk()) LOG(ERROR) << call << ": " << status.getDescription();
}

PlugOrientation toPlugOrientation(const PortState& state) {
    if (!state.connected) {
        // Moisture hides what is plugged in
        return state.moisture.value_or(false) ? PlugOrientation::UNKNOWN
                                              : PlugOrientation::UNPLUGGED;
    }
    switch (state.orientation) {
        case Orientation::NORMAL:
            return PlugOrientation::PLUGGED_NORMAL;
        case Orientation::REVERSE:
            return PlugOrientation::PLUGGED_FLIPPED;
        case Orientation::UNKNOWN:
            return PlugOrientation::PLUGGED_UNKNOWN;
    }
}

AidlPowerProfile toPowerProfile(const PowerProfile& profile) {
    using Kind = PowerProfile::Kind;

    switch (profile.kind) {
        case Kind::RP_DEFAULT:
            return TypecDefault{.maxCurrentMa = profile.maxMa};
        case Kind::RP_1_5A:
            return AidlPowerProfile::make<AidlPowerProfile::typec15AProfile>(true);
        case Kind::RP_3_0A:
            return AidlPowerProfile::make<AidlPowerProfile::typec30AProfile>(true);
        case Kind::FIXED:
            return UsbPdFixed{.voltageMv = profile.maxMv, .maxCurrentMa = profile.maxMa};
        case Kind::VARIABLE:
            return UsbPdVariable{.maxVoltageMv = profile.maxMv,
                                 .minVoltageMv = profile.minMv,
                                 .maxCurrentMa = profile.maxMa};
        case Kind::BATTERY:
            return UsbPdBattery{.maxVoltageMv = profile.maxMv,
                                .minVoltageMv = profile.minMv,
                                .maxPowerMw = profile.maxMw};
        case Kind::PPS:
            return UsbPdSprPps{.maxVoltageMv = profile.maxMv,
                               .minVoltageMv = profile.minMv,
                               .maxCurrentMa = profile.maxMa};
        case Kind::AVS:
            return UsbPdSprAvs{.maxCurrent15vMa = profile.max15vMa,
                               .maxCurrent20vMa = profile.max20vMa};
    }
}

std::vector<std::optional<AidlPowerProfile>> toPowerProfiles(
        const std::vector<PowerProfile>& profiles) {
    std::vector<std::optional<AidlPowerProfile>> result;
    for (const auto& profile : profiles) result.emplace_back(toPowerProfile(profile));
    return result;
}

std::vector<std::optional<PowerProfileMatchResult>> toMatchResults(
        const std::vector<PowerMatch>& matches) {
    std::vector<std::optional<PowerProfileMatchResult>> results;
    for (const auto& match : matches) {
        PowerProfileMatchResult result;
        result.portIndex = static_cast<int>(match.sink);
        result.partnerIndex = static_cast<int>(match.source);
        result.result = toPowerProfile(match.result);
        results.emplace_back(std::move(result));
    }
    return results;
}

UsbPdRev toPdRevision(const std::string& revision) {
    if (revision == "2.0") return UsbPdRev::PD2P0;
    if (revision == "3.0") return UsbPdRev::PD3P0;
    if (revision == "3.1") return UsbPdRev::PD3P1;
    if (revision == "3.2") return UsbPdRev::PD3P2;
    return UsbPdRev::UNKNOWN;
}

PeripheralIdentity toPeripheralIdentity(const Identity& identity) {
    PeripheralIdentity result;
    result.pdRevision = toPdRevision(identity.pdRevision);
    result.idHeader = static_cast<int32_t>(identity.idHeader);
    result.certStat = static_cast<int32_t>(identity.certStat);
    result.productVdo = static_cast<int32_t>(identity.product);
    result.productTypeVdos.assign(identity.productTypeVdos.begin(), identity.productTypeVdos.end());
    return result;
}

DisplayPortAltModeStatus toAltModeStatus(DisplayPortStatus status) {
    switch (status) {
        case DisplayPortStatus::UNKNOWN:
            return DisplayPortAltModeStatus::UNKNOWN;
        case DisplayPortStatus::NOT_CAPABLE:
            return DisplayPortAltModeStatus::NOT_CAPABLE;
        case DisplayPortStatus::CAPABLE:
            return DisplayPortAltModeStatus::CAPABLE;
        case DisplayPortStatus::ENABLED:
            return DisplayPortAltModeStatus::ENABLED;
    }
}

DisplayPortAltModePinAssignment toPinAssignment(char pins) {
    if (pins < 'A' || pins > 'F') return DisplayPortAltModePinAssignment::NONE;
    return static_cast<DisplayPortAltModePinAssignment>(
            static_cast<int>(DisplayPortAltModePinAssignment::A) + pins - 'A');
}

DisplayPortData toDisplayPortData(const DisplayPort& displayPort) {
    DisplayPortData data;
    data.partnerSinkStatus = toAltModeStatus(displayPort.status);
    // The chip doesn't ask the cable, but one that is in use can do it
    if (displayPort.status == DisplayPortStatus::ENABLED) {
        data.cableStatus = DisplayPortAltModeStatus::ENABLED;
    }
    data.pinAssignment = toPinAssignment(displayPort.pins);
    data.hpd = displayPort.hotPlug;
    data.commonData = AltModeCommonData{.isActive = displayPort.pins != 0};
    return data;
}

void setPartner(const PortState& state, Usb::PortStatus* status) {
    PortPartnerStatus partner;
    if (state.partnerIdentity) partner.identity = toPeripheralIdentity(*state.partnerIdentity);
    if (state.displayPort.vdo != 0) {
        DisplayPortData data = toDisplayPortData(state.displayPort);
        data.commonData->vdo = static_cast<int32_t>(state.displayPort.vdo);
        partner.supportedAltModes.emplace_back(std::move(data));
    }
    partner.sinkPowerProfiles.emplace();
    partner.sourcePowerProfiles = toPowerProfiles(state.partnerSourceProfiles);
    status->sinkMatchResults =
            toMatchResults(matchPowerProfiles(state.sinkProfiles, state.partnerSourceProfiles));

    partner.activePowerRole = state.source ? PortPowerRole::SINK : PortPowerRole::SOURCE;
    partner.activeDataRole = state.host ? PortDataRole::DEVICE : PortDataRole::HOST;

    switch (state.partnerType) {
        case PartnerType::SDP:
            partner.bc12Type = Bc12Type::SDP;
            status->powerBrickStatus = PowerBrickStatus::NOT_CONNECTED;
            break;
        case PartnerType::CDP:
            partner.bc12Type = Bc12Type::CDP;
            status->powerBrickStatus = PowerBrickStatus::NOT_CONNECTED;
            break;
        case PartnerType::DCP:
            partner.bc12Type = Bc12Type::DCP;
            status->powerBrickStatus = PowerBrickStatus::CONNECTED;
            break;
        case PartnerType::UNKNOWN:
            break;
    }
    status->partnerStatus = std::move(partner);
}

Usb::PortStatus toPortStatus(const PortState& state) {
    Usb::PortStatus status;
    status.portName = TypecPort::kName;
    status.supportedModes = {PortMode::DRP};
    status.canChangeMode = true;
    status.powerBrickStatus = PowerBrickStatus::UNKNOWN;
    status.supportsPartnerBc12Type = true;
    status.plugOrientation = toPlugOrientation(state);
    status.powerTransferLimited = state.powerLimited.value_or(false);

    // As a sink. What it tells its partners that it gives, only the chip knows.
    status.supportsPowerProfiles = true;
    status.sinkPowerProfiles = toPowerProfiles(state.sinkProfiles);
    status.sourcePowerProfiles.emplace();
    status.sinkMatchResults.emplace();
    status.sourceMatchResults.emplace();

    DisplayPortData displayPort = toDisplayPortData(state.displayPort);
    displayPort.commonData->priority = 0;  // it is the only one
    status.supportedAltModes.emplace_back(std::move(displayPort));

    for (const auto& device : state.devices) {
        status.downstreamConnections.push_back(
                UsbDeviceRef{.sysfsPath = device.path, .busnum = device.bus, .devnum = device.device});
    }

    if (state.connected && state.audioAccessory) {
        // Headphones have no roles. The tablet can't play to them, which
        // Android says as the mode isn't among the supported ones.
        status.currentMode = PortMode::AUDIO_ACCESSORY;
        status.canChangeMode = false;
    } else if (state.connected) {
        status.currentPowerRole = state.source ? PortPowerRole::SOURCE : PortPowerRole::SINK;
        status.currentDataRole = state.host ? PortDataRole::HOST : PortDataRole::DEVICE;
        status.canChangePowerRole = state.canSwapRoles;
        status.canChangeDataRole = state.canSwapRoles;
        if (state.debugAccessory) {
            status.currentMode = PortMode::DEBUG_ACCESSORY;
        } else {
            status.currentMode = state.host ? PortMode::DFP : PortMode::UFP;
        }
        setPartner(state, &status);
    }

    if (!state.dataEnabled.value_or(true)) {
        status.usbDataStatus.push_back(UsbDataStatus::DISABLED_FORCE);
    }

    // The chip decides by itself, and leaves a wet port off until it is dry
    if (state.moisture) {
        status.supportedContaminantProtectionModes = {ContaminantProtectionMode::FORCE_DISABLE};
        if (*state.moisture) {
            status.contaminantDetectionStatus = ContaminantDetectionStatus::DETECTED;
            status.contaminantProtectionStatus = ContaminantProtectionStatus::FORCE_DISABLE;
            status.usbDataStatus.push_back(UsbDataStatus::DISABLED_CONTAMINANT);
        } else {
            status.contaminantDetectionStatus = ContaminantDetectionStatus::NOT_DETECTED;
        }
    } else {
        status.supportedContaminantProtectionModes = {ContaminantProtectionMode::NONE};
    }

    if (status.usbDataStatus.empty()) status.usbDataStatus.push_back(UsbDataStatus::ENABLED);

    status.supportsComplianceWarnings = state.badCable.has_value();
    if (state.badCable.value_or(false)) {
        status.complianceWarnings.push_back(ComplianceWarning::OTHER);
    }
    if (state.debugAccessory) {
        status.complianceWarnings.push_back(ComplianceWarning::DEBUG_ACCESSORY);
    }
    return status;
}

}  // namespace

Usb::Usb(TypecPort port) : port_(std::move(port)) {}

bool Usb::init() {
    uevents_.reset(uevent_open_socket(kUeventBufferSize, true));
    if (!uevents_.ok()) {
        PLOG(ERROR) << "Cannot listen for uevents";
        return false;
    }
    listener_ = std::thread(&Usb::listen, this);
    return true;
}

void Usb::listen() {
    std::string buffer(kUeventSize, '\0');

    while (true) {
        const ssize_t size =
                uevent_kernel_multicast_recv(uevents_.get(), buffer.data(), buffer.size());
        if (size < 0) {
            // Not from the kernel, or some were lost
            if (errno == EIO || errno == EINTR) continue;
            if (errno != ENOBUFS) PLOG(FATAL) << "Cannot read uevents";
        } else if (!TypecPort::isPortEvent(std::string_view(buffer.data(), size))) {
            continue;
        }
        updateStatus(false);
        restorePortType();
    }
}

void Usb::updateStatus(bool force) {
    // Read with the lock held, so that no older status is told last
    std::lock_guard lock(lock_);
    PortState state = port_.state();
    if (resetting_ && state.dataEnabled) state.dataEnabled = true;
    changed_.notify_all();

    PortStatus status = toPortStatus(state);
    if (!force && status == status_) return;

    LOG(INFO) << status.toString();
    status_ = std::move(status);
    if (callback_) {
        check(callback_->notifyPortStatusChange({*status_}, Status::SUCCESS),
              "notifyPortStatusChange");
    }
}

void Usb::restorePortType() {
    std::unique_lock lock(type_lock_, std::try_to_lock);
    if (!lock || port_.connected()) return;

    const auto type = port_.type();
    if (type && *type != PortType::DUAL) port_.setType(PortType::DUAL);
}

std::shared_ptr<Usb::IUsbCallback> Usb::callback() {
    std::lock_guard lock(lock_);
    if (!callback_) LOG(ERROR) << "No callback to tell the result";
    return callback_;
}

ScopedAStatus Usb::setCallback(const std::shared_ptr<IUsbCallback>& callback) {
    std::lock_guard lock(lock_);
    callback_ = callback;
    return ScopedAStatus::ok();
}

ScopedAStatus Usb::queryPortStatus(int64_t transactionId) {
    updateStatus(true);
    if (const auto cb = callback()) {
        check(cb->notifyQueryPortStatus("all", Status::SUCCESS, transactionId),
              "notifyQueryPortStatus");
    }
    return ScopedAStatus::ok();
}

ScopedAStatus Usb::queryStaticPortInformation(const std::string& portName, int64_t transactionId) {
    const auto cb = callback();
    if (!cb) return ScopedAStatus::ok();

    StaticPortInformation info;
    info.portName = portName;
    Status status = Status::INVALID_ARGUMENT;
    if (portName == TypecPort::kName) {
        status = Status::SUCCESS;
        info.sysfsPath = port_.path();
        info.connectorType = ConnectorType::C;
        // Held upright, in the middle of the lower edge
        info.physicalLocation.panel = Panel::BOTTOM;
        info.physicalLocation.horizontalPosition = HorizontalPosition::CENTER;
        info.physicalLocation.verticalPosition = VerticalPosition::CENTER;
        info.capabilities = {Capability::HOST_MODE, Capability::DEVICE_MODE};
        info.powerRolesSupported = {PortPowerRole::SOURCE, PortPowerRole::SINK};
        info.dataRolesSupported = {PortDataRole::HOST, PortDataRole::DEVICE};
        info.linkedHostUSBPortPaths = {kUsb2HostPort, kUsb3HostPort};
        info.linkedDeviceUSBPortPaths = {kUsbController};
        info.linkedDisplayPaths = {kDisplayConnector};
        info.linkedPowerSupplyPaths = {port_.supplyPath()};
        info.usbRootHubSpeedsSupported = {UsbSpeed::USB2_480_MBITPS, UsbSpeed::USB3_5_GBITPS};
        // The redriver goes up to HBR2
        info.displayLinkSpeedsSupported = {DisplayLinkSpeed::RBR_1P62, DisplayLinkSpeed::HBR_2P7,
                                           DisplayLinkSpeed::HBR2_5P4};
    }
    check(cb->notifyQueryStaticPortInformation(portName, info, status, transactionId),
          "notifyQueryStaticPortInformation");
    return ScopedAStatus::ok();
}

// Detaches what is on the port, and waits for it to come back in the other
// role. If it doesn't, the port gets both roles again.
Usb::Status Usb::switchMode(PortType type) {
    std::lock_guard type_lock(type_lock_);

    if (!port_.setType(type)) return Status::ERROR;
    if (type == PortType::DUAL) return Status::SUCCESS;

    {
        std::unique_lock lock(lock_);
        if (changed_.wait_for(lock, kPartnerTimeout, [this] { return port_.connected(); })) {
            return Status::SUCCESS;
        }
    }
    LOG(ERROR) << "Nothing attached in the other role";
    port_.setType(PortType::DUAL);
    return Status::ERROR;
}

ScopedAStatus Usb::switchRole(const std::string& portName, const PortRole& role,
                              int64_t transactionId) {
    Status status = Status::INVALID_ARGUMENT;

    if (portName == TypecPort::kName) {
        switch (role.getTag()) {
            case PortRole::powerRole: {
                const auto power = role.get<PortRole::powerRole>();
                if (power == PortPowerRole::NONE) break;
                status = port_.setSource(power == PortPowerRole::SOURCE) ? Status::SUCCESS
                                                                        : Status::ERROR;
                break;
            }
            case PortRole::dataRole: {
                const auto data = role.get<PortRole::dataRole>();
                if (data == PortDataRole::NONE) break;
                status = port_.setHost(data == PortDataRole::HOST) ? Status::SUCCESS
                                                                  : Status::ERROR;
                break;
            }
            case PortRole::mode:
                switch (role.get<PortRole::mode>()) {
                    case PortMode::DFP:
                        status = switchMode(PortType::SOURCE);
                        break;
                    case PortMode::UFP:
                        status = switchMode(PortType::SINK);
                        break;
                    case PortMode::DRP:
                        status = switchMode(PortType::DUAL);
                        break;
                    default:
                        break;
                }
                break;
        }
    }

    updateStatus(false);
    // It may have been unplugged meanwhile
    restorePortType();
    if (const auto cb = callback()) {
        check(cb->notifyRoleSwitchStatus(portName, role, status, transactionId),
              "notifyRoleSwitchStatus");
    }
    return ScopedAStatus::ok();
}

ScopedAStatus Usb::enableUsbData(const std::string& portName, bool enable, int64_t transactionId) {
    Status status;
    if (portName != TypecPort::kName) {
        status = Status::INVALID_ARGUMENT;
    } else if (!port_.state().dataEnabled) {
        // An older kernel, whose USB data is always on
        status = enable ? Status::SUCCESS : Status::NOT_SUPPORTED;
    } else {
        status = port_.setDataEnabled(enable) ? Status::SUCCESS : Status::ERROR;
    }

    // The status first: the framework reads it once it has the result
    updateStatus(false);
    if (const auto cb = callback()) {
        check(cb->notifyEnableUsbDataStatus(portName, enable, status, transactionId),
              "notifyEnableUsbDataStatus");
    }
    return ScopedAStatus::ok();
}

ScopedAStatus Usb::resetUsbPort(const std::string& portName, int64_t transactionId) {
    Status status = Status::ERROR;
    if (portName != TypecPort::kName) {
        status = Status::INVALID_ARGUMENT;
    } else if (const auto enabled = port_.state().dataEnabled; !enabled) {
        status = Status::NOT_SUPPORTED;
    } else if (*enabled) {
        // As if the cable was pulled for a moment, for the data only
        resetting_ = true;
        const bool off = port_.setDataEnabled(false);
        std::this_thread::sleep_for(kResetTime);
        const bool on = port_.setDataEnabled(true);
        resetting_ = false;
        if (off && on) status = Status::SUCCESS;
    }

    updateStatus(false);
    if (const auto cb = callback()) {
        check(cb->notifyResetUsbPortStatus(portName, status, transactionId),
              "notifyResetUsbPortStatus");
    }
    return ScopedAStatus::ok();
}

// A dock doesn't turn the USB data off here
ScopedAStatus Usb::enableUsbDataWhileDocked(const std::string& portName, int64_t transactionId) {
    if (const auto cb = callback()) {
        check(cb->notifyEnableUsbDataWhileDockedStatus(portName, Status::NOT_SUPPORTED,
                                                       transactionId),
              "notifyEnableUsbDataWhileDockedStatus");
    }
    return ScopedAStatus::ok();
}

// Only what the tablet takes: it always powers what it is the source for
ScopedAStatus Usb::limitPowerTransfer(const std::string& portName, bool limit,
                                      int64_t transactionId) {
    Status status;
    if (portName != TypecPort::kName) {
        status = Status::INVALID_ARGUMENT;
    } else if (const PortState state = port_.state(); !state.powerLimited) {
        // An older kernel, without a limit
        status = limit ? Status::NOT_SUPPORTED : Status::SUCCESS;
    } else if (limit && state.connected && state.source) {
        status = Status::NOT_SUPPORTED;
    } else {
        status = port_.setPowerLimited(limit) ? Status::SUCCESS : Status::ERROR;
    }

    // The status first: the framework reads it once it has the result
    updateStatus(false);
    if (const auto cb = callback()) {
        check(cb->notifyLimitPowerTransferStatus(portName, limit, status, transactionId),
              "notifyLimitPowerTransferStatus");
    }
    return ScopedAStatus::ok();
}

// The chip's detection is always on
ScopedAStatus Usb::enableContaminantPresenceDetection(const std::string& portName, bool /*enable*/,
                                                      int64_t transactionId) {
    if (const auto cb = callback()) {
        check(cb->notifyContaminantEnabledStatus(portName, true, Status::NOT_SUPPORTED,
                                                 transactionId),
              "notifyContaminantEnabledStatus");
    }
    return ScopedAStatus::ok();
}

}  // namespace gts6lwifi::usb
