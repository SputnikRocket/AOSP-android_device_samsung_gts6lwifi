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

#include <android-base/file.h>
#include <gtest/gtest.h>

namespace gts6lwifi::usb {
namespace {

using namespace std::string_literals;

using ::android::base::ReadFileToString;
using ::android::base::WriteStringToFile;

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

TEST(IsPortEventTest, OnlyThePort) {
    EXPECT_TRUE(TypecPort::isPortEvent(
            "add@/devices/a/typec/port0/port0-partner\0ACTION=add\0SUBSYSTEM=typec\0"s));
    EXPECT_TRUE(TypecPort::isPortEvent(
            "change@/a\0SUBSYSTEM=power_supply\0POWER_SUPPLY_NAME=sm5705-usb\0"s));
    EXPECT_FALSE(TypecPort::isPortEvent(
            "change@/a\0SUBSYSTEM=power_supply\0POWER_SUPPLY_NAME=sm5705-fuel-gauge\0"s));
    EXPECT_FALSE(TypecPort::isPortEvent("change@/a\0POWER_SUPPLY_NAME=sm5705-usb"s));
    EXPECT_FALSE(TypecPort::isPortEvent(""));
}

}  // namespace
}  // namespace gts6lwifi::usb
