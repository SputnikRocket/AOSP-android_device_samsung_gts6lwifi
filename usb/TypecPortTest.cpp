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


#include "TypecPort.h"

#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <android-base/file.h>
#include <gtest/gtest.h>

namespace gts6lwifi::usb {
namespace {

using namespace std::string_literals;

using ::android::base::ReadFileToString;
using ::android::base::WriteStringToFile;

using Kind = PowerProfile::Kind;

// A sysfs with the port, whose files' names and content are the kernel's
class TypecPortTest : public ::testing::Test {
  protected:
    void SetUp() override {
        for (const char* path : {"/class", "/class/typec", "/class/typec/port0", "/s2mm005", "/muic",
                                 "/class/power_supply", "/class/power_supply/s2mm005-typec",
                                 "/class/power_supply/sm5705-usb"}) {
            ASSERT_EQ(mkdir((root() + path).c_str(), 0755), 0) << path;
        }
        ASSERT_EQ(symlink("../../../s2mm005", (typec() + "/device").c_str()), 0);
        ASSERT_EQ(symlink("../../../muic", (supply() + "/device").c_str()), 0);

        put(typec() + "/power_role", "source [sink]\n");
        put(typec() + "/data_role", "host [device]\n");
        put(typec() + "/port_type", "[dual] source sink\n");
        put(typec() + "/orientation", "unknown\n");
        put(supply() + "/usb_type", "[Unknown] SDP CDP DCP\n");
        put(root() + "/class/power_supply/s2mm005-typec/health", "Unknown\n");
        put(root() + "/s2mm005/moisture_detected", "0\n");
        put(root() + "/s2mm005/usb_data_enabled", "1\n");
        put(root() + "/muic/usb_data_enabled", "1\n");
    }

    void plugIn(const std::string& pd) {
        const std::string partner = typec() + "-partner";
        ASSERT_EQ(mkdir(partner.c_str(), 0755), 0);
        put(partner + "/supports_usb_power_delivery", pd + "\n");
        put(partner + "/accessory_mode", "none\n");
    }

    std::string root() const { return dir_.path; }
    std::string typec() const { return root() + "/class/typec/port0"; }
    std::string supply() const { return root() + "/class/power_supply/sm5705-usb"; }

    void put(const std::string& path, const std::string& content) {
        ASSERT_TRUE(WriteStringToFile(content, path)) << path;
    }
    // A directory, and those above it
    void make(const std::string& path) {
        for (size_t end = root().size(); end != std::string::npos;) {
            end = path.find('/', end + 1);
            mkdir(path.substr(0, end).c_str(), 0755);
        }
        ASSERT_EQ(access(path.c_str(), F_OK), 0) << path;
    }
    void putFixed(const std::string& path, int mv, const std::string& current, int ma) {
        make(path);
        put(path + "/voltage", std::to_string(mv) + "mV\n");
        put(path + "/" + current, std::to_string(ma) + "mA\n");
    }
    std::string get(const std::string& path) const {
        std::string content;
        ReadFileToString(path, &content);
        return content;
    }

    TemporaryDir dir_;  // android-base/file.h's
};

TEST_F(TypecPortTest, Unplugged) {
    const PortState state = TypecPort(root()).state();
    EXPECT_FALSE(state.connected);
    EXPECT_EQ(state.moisture, false);
    EXPECT_EQ(state.badCable, false);
    EXPECT_EQ(state.dataEnabled, true);
}

TEST_F(TypecPortTest, SinkOnAComputer) {
    plugIn("no");
    put(typec() + "/orientation", "reverse\n");
    put(supply() + "/usb_type", "Unknown [SDP] CDP DCP\n");

    const PortState state = TypecPort(root()).state();
    EXPECT_TRUE(state.connected);
    EXPECT_FALSE(state.source);
    EXPECT_FALSE(state.host);
    EXPECT_FALSE(state.canSwapRoles);
    EXPECT_EQ(state.orientation, Orientation::REVERSE);
    EXPECT_EQ(state.partnerType, PartnerType::SDP);
}

TEST_F(TypecPortTest, SourceForAPdPartner) {
    plugIn("yes");
    put(typec() + "/power_role", "[source] sink\n");
    put(typec() + "/data_role", "[host] device\n");
    // What the port's type was before
    put(supply() + "/usb_type", "Unknown SDP CDP [DCP]\n");

    const PortState state = TypecPort(root()).state();
    EXPECT_TRUE(state.source);
    EXPECT_TRUE(state.host);
    EXPECT_TRUE(state.canSwapRoles);
    EXPECT_EQ(state.partnerType, PartnerType::UNKNOWN);
}

TEST_F(TypecPortTest, Accessory) {
    plugIn("no");
    put(typec() + "-partner/accessory_mode", "analog_audio\n");
    EXPECT_TRUE(TypecPort(root()).state().audioAccessory);
    EXPECT_FALSE(TypecPort(root()).state().debugAccessory);
}

TEST_F(TypecPortTest, MoistureIsNoBadCable) {
    const std::string health = root() + "/class/power_supply/s2mm005-typec/health";
    put(health, "Unspecified failure\n");
    EXPECT_EQ(TypecPort(root()).state().badCable, true);

    put(root() + "/s2mm005/moisture_detected", "1\n");
    EXPECT_EQ(TypecPort(root()).state().moisture, true);
    EXPECT_EQ(TypecPort(root()).state().badCable, false);
}

TEST_F(TypecPortTest, DataIsOffOnceBothDriversSay) {
    const TypecPort port(root());
    ASSERT_TRUE(port.setDataEnabled(false));
    EXPECT_EQ(get(root() + "/s2mm005/usb_data_enabled"), "0");
    EXPECT_EQ(get(root() + "/muic/usb_data_enabled"), "0");
    EXPECT_EQ(port.state().dataEnabled, false);

    put(root() + "/muic/usb_data_enabled", "1\n");
    EXPECT_EQ(port.state().dataEnabled, true);
}

TEST_F(TypecPortTest, OlderKernel) {
    unlink((root() + "/s2mm005/moisture_detected").c_str());
    unlink((root() + "/s2mm005/usb_data_enabled").c_str());
    unlink((root() + "/muic/usb_data_enabled").c_str());
    unlink((root() + "/class/power_supply/s2mm005-typec/health").c_str());

    const PortState state = TypecPort(root()).state();
    EXPECT_FALSE(state.moisture);
    EXPECT_FALSE(state.dataEnabled);
    EXPECT_FALSE(state.badCable);
}

TEST_F(TypecPortTest, Roles) {
    const TypecPort port(root());
    EXPECT_EQ(port.type(), PortType::DUAL);
    EXPECT_TRUE(port.setType(PortType::SINK));
    EXPECT_EQ(get(typec() + "/port_type"), "sink");
    EXPECT_EQ(port.type(), PortType::SINK);
    EXPECT_TRUE(port.setSource(true));
    EXPECT_EQ(get(typec() + "/power_role"), "source");
    EXPECT_TRUE(port.setHost(false));
    EXPECT_EQ(get(typec() + "/data_role"), "device");
}

TEST_F(TypecPortTest, PowerProfiles) {
    const std::string sink = typec() + "/usb_power_delivery/sink-capabilities";
    putFixed(sink + "/1:fixed_supply", 5000, "operational_current", 3000);
    make(sink + "/2:variable_supply");
    put(sink + "/2:variable_supply/minimum_voltage", "5000mV\n");
    put(sink + "/2:variable_supply/maximum_voltage", "9000mV\n");
    put(sink + "/2:variable_supply/operational_current", "2000mA\n");
    put(typec() + "/power_operation_mode", "usb_power_delivery\n");

    plugIn("yes");
    const std::string source = typec() + "-partner/usb_power_delivery/source-capabilities";
    putFixed(source + "/2:fixed_supply", 9000, "maximum_current", 3000);
    putFixed(source + "/1:fixed_supply", 5000, "maximum_current", 2400);
    putFixed(source + "/3:fixed_supply", 15000, "maximum_current", 1800);

    const PortState state = TypecPort(root()).state();
    // Three for Rp, then the objects
    ASSERT_EQ(state.sinkProfiles.size(), 5u);
    EXPECT_EQ(state.sinkProfiles[3],
              (PowerProfile{.kind = Kind::FIXED, .maxMv = 5000, .maxMa = 3000}));
    // In their order, whatever the directory's
    ASSERT_EQ(state.partnerSourceProfiles.size(), 3u);
    EXPECT_EQ(state.partnerSourceProfiles[0].maxMv, 5000);
    EXPECT_EQ(state.partnerSourceProfiles[1].maxMv, 9000);

    const std::vector<PowerMatch> matches =
            matchPowerProfiles(state.sinkProfiles, state.partnerSourceProfiles);
    ASSERT_EQ(matches.size(), 3u);
    EXPECT_EQ(matches[0],
              (PowerMatch{3, 0, {.kind = Kind::FIXED, .maxMv = 5000, .maxMa = 2400}}));
    EXPECT_EQ(matches[2],
              (PowerMatch{4, 1, {.kind = Kind::FIXED, .maxMv = 9000, .maxMa = 2000}}));
}

TEST_F(TypecPortTest, PowerProfilesFromRp) {
    put(typec() + "/power_operation_mode", "1.5A\n");
    put(supply() + "/usb_type", "Unknown SDP CDP [DCP]\n");
    plugIn("no");

    const PortState state = TypecPort(root()).state();
    ASSERT_EQ(state.partnerSourceProfiles.size(), 2u);
    EXPECT_EQ(state.partnerSourceProfiles[0],
              (PowerProfile{.kind = Kind::RP_DEFAULT, .maxMv = 5000, .maxMa = 1500}));
    EXPECT_EQ(state.partnerSourceProfiles[1].kind, Kind::RP_1_5A);

    put(typec() + "/power_role", "[source] sink\n");
    EXPECT_TRUE(TypecPort(root()).state().partnerSourceProfiles.empty());
}

TEST(MatchPowerProfilesTest, Ranges) {
    const PowerProfile sink = {.kind = Kind::PPS, .minMv = 3300, .maxMv = 11000, .maxMa = 2000};
    PowerProfile source = {.kind = Kind::PPS, .minMv = 3300, .maxMv = 5900, .maxMa = 3000};
    EXPECT_TRUE(matchPowerProfiles({sink}, {source}).empty());
    source.maxMv = 16000;
    const auto matches = matchPowerProfiles({sink}, {source});
    ASSERT_EQ(matches.size(), 1u);
    EXPECT_EQ(matches[0].result, sink);

    const PowerProfile avs = {.kind = Kind::AVS, .max15vMa = 3000};
    EXPECT_TRUE(matchPowerProfiles({avs}, {{.kind = Kind::AVS, .max20vMa = 3000}}).empty());
    EXPECT_EQ(matchPowerProfiles({avs}, {{.kind = Kind::AVS, .max15vMa = 2000}}).size(), 1u);
}

TEST_F(TypecPortTest, PowerLimit) {
    const TypecPort port(root());
    EXPECT_FALSE(port.state().powerLimited);  // an older kernel

    put(supply() + "/input_current_limit", "3000000\n");
    EXPECT_EQ(port.state().powerLimited, false);
    ASSERT_TRUE(port.setPowerLimited(true));
    EXPECT_EQ(port.state().powerLimited, true);
    ASSERT_TRUE(port.setPowerLimited(false));
    EXPECT_EQ(port.state().powerLimited, false);
}

TEST_F(TypecPortTest, DisplayPort) {
    const TypecPort port(root());
    const std::string displayPort = root() + "/s2mm005/displayport";
    EXPECT_EQ(port.state().displayPort.status, DisplayPortStatus::UNKNOWN);

    plugIn("yes");
    make(displayPort);
    put(displayPort + "/vdo", "0x00000000\n");
    put(displayPort + "/pin_assignment", "\n");
    put(displayPort + "/hpd", "0\n");
    make(typec() + "-partner/identity");
    put(typec() + "-partner/identity/id_header", "0x00000000\n");
    EXPECT_EQ(port.state().displayPort.status, DisplayPortStatus::UNKNOWN);
    EXPECT_FALSE(port.state().partnerIdentity);

    // A charger, then a hub with alternate modes
    put(typec() + "-partner/identity/id_header", "0x000004e8\n");
    EXPECT_EQ(port.state().displayPort.status, DisplayPortStatus::NOT_CAPABLE);
    put(typec() + "-partner/identity/id_header", "0x6c0004e8\n");
    EXPECT_EQ(port.state().displayPort.status, DisplayPortStatus::UNKNOWN);

    put(displayPort + "/vdo", "0x00000c05\n");
    put(displayPort + "/pin_assignment", "C D\n");
    EXPECT_EQ(port.state().displayPort.status, DisplayPortStatus::CAPABLE);
    EXPECT_EQ(port.state().displayPort.pins, 0);

    put(displayPort + "/pin_assignment", "C [D]\n");
    put(displayPort + "/hpd", "1\n");
    const DisplayPort enabled = port.state().displayPort;
    EXPECT_EQ(enabled.status, DisplayPortStatus::ENABLED);
    EXPECT_EQ(enabled.vdo, 0xc05u);
    EXPECT_EQ(enabled.pins, 'D');
    EXPECT_TRUE(enabled.hotPlug);
}

TEST_F(TypecPortTest, Identity) {
    plugIn("yes");
    const std::string partner = typec() + "-partner";
    make(partner + "/identity");
    put(partner + "/usb_power_delivery_revision", "3.0\n");
    put(partner + "/identity/id_header", "0x6c0004e8\n");
    put(partner + "/identity/cert_stat", "0x00000001\n");
    put(partner + "/identity/product", "0xa0200100\n");
    put(partner + "/identity/product_type_vdo1", "0x1100001b\n");
    put(partner + "/identity/product_type_vdo2", "0x00000000\n");

    const auto identity = TypecPort(root()).state().partnerIdentity;
    ASSERT_TRUE(identity);
    EXPECT_EQ(identity->pdRevision, "3.0");
    EXPECT_EQ(identity->product, 0xa0200100u);
    EXPECT_EQ(identity->productTypeVdos, std::vector<uint32_t>{0x1100001b});
}

TEST_F(TypecPortTest, Devices) {
    const std::string devices = root() + "/bus/usb/devices";
    for (const char* name : {"/usb1", "/1-1.2", "/1-1", "/1-1:1.0", "/2-1"}) make(devices + name);
    for (const char* name : {"/usb1", "/1-1", "/1-1.2"}) put(devices + name + "/busnum", "1\n");
    put(devices + "/1-1/devnum", "2\n");
    put(devices + "/1-1.2/devnum", "5\n");
    plugIn("no");
    EXPECT_TRUE(TypecPort(root()).state().devices.empty());

    put(typec() + "/data_role", "[host] device\n");
    const auto found = TypecPort(root()).state().devices;
    ASSERT_EQ(found.size(), 2u);
    EXPECT_EQ(found[0].path, devices + "/1-1");
    EXPECT_EQ(found[1].path, devices + "/1-1.2");
    EXPECT_EQ(found[1].bus, 1);
    EXPECT_EQ(found[1].device, 5);
}

TEST(IsPortEventTest, OnlyThePort) {
    EXPECT_TRUE(TypecPort::isPortEvent(
            "add@/devices/a/typec/port0/port0-partner\0ACTION=add\0SUBSYSTEM=typec\0"s));
    EXPECT_TRUE(TypecPort::isPortEvent(
            "change@/a\0SUBSYSTEM=power_supply\0POWER_SUPPLY_NAME=sm5705-usb\0"s));
    EXPECT_FALSE(TypecPort::isPortEvent(
            "change@/a\0SUBSYSTEM=power_supply\0POWER_SUPPLY_NAME=sm5705-fuel-gauge\0"s));
    EXPECT_FALSE(TypecPort::isPortEvent("change@/a\0POWER_SUPPLY_NAME=sm5705-usb"s));
    EXPECT_TRUE(TypecPort::isPortEvent("change@/a\0SUBSYSTEM=i2c\0DRIVER=s2mm005\0"s));
    EXPECT_TRUE(TypecPort::isPortEvent("remove@/a\0SUBSYSTEM=usb\0DEVTYPE=usb_device\0"s));
    EXPECT_FALSE(TypecPort::isPortEvent("add@/a\0SUBSYSTEM=usb\0DEVTYPE=usb_interface\0"s));
    EXPECT_FALSE(TypecPort::isPortEvent(""));
}

}  // namespace
}  // namespace gts6lwifi::usb
