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

#include "Gadget.h"

#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include <android-base/file.h>
#include <gtest/gtest.h>

namespace gts6lwifi::usb {
namespace {

using ::android::base::ReadFileToString;
using ::android::base::WriteStringToFile;

// A directory with the files of configfs, functionfs and sysfs that Gadget
// uses. Unlike the kernel's, they keep what is written to them.
class GadgetTest : public ::testing::Test {
  protected:
    void SetUp() override {
        for (const char* directory :
             {"g1", "g1/os_desc", "g1/configs", "g1/configs/b.1", "g1/functions", "ffs", "ffs/adb",
              "ffs/mtp", "ffs/ptp", "ffs/aoa", "ffs/ctrl", "udc"}) {
            makeDirectory(directory);
        }
        for (const char* function : {"ffs.adb", "ffs.mtp", "ffs.ptp", "ffs.aoa", "ffs.ctrl",
                                     "midi.gs5", "ncm.gs6", "uvc.0"}) {
            makeDirectory(std::string("g1/functions/") + function);
        }
        for (const char* file : {"UDC", "idVendor", "idProduct", "bDeviceClass", "bDeviceSubClass",
                                 "bDeviceProtocol", "os_desc/use"}) {
            put(std::string("g1/") + file, "\n");
        }
    }

    void makeDirectory(const std::string& name) {
        ASSERT_EQ(mkdir(path(name).c_str(), 0755), 0) << name;
    }
    void put(const std::string& file, const std::string& value) {
        ASSERT_TRUE(WriteStringToFile(value, path(file))) << file;
    }
    std::string get(const std::string& file) {
        std::string value;
        EXPECT_TRUE(ReadFileToString(path(file), &value)) << file;
        return value;
    }
    bool linked(const std::string& function) {
        return access(path("g1/configs/b.1/" + function).c_str(), F_OK) == 0;
    }
    std::string path(const std::string& name) { return directory_.path + ("/" + name); }

    const TemporaryDir directory_;
    const Gadget gadget_{path("g1"), path("ffs"), path("udc")};
};

TEST_F(GadgetTest, Supported) {
    EXPECT_FALSE(Gadget::isSupported(0));
    EXPECT_FALSE(Gadget::isSupported(kControl));
    for (const int64_t function : {kMtp, kPtp, kMidi, kNcm, kUvc, kAccessory}) {
        EXPECT_TRUE(Gadget::isSupported(function)) << function;
        EXPECT_TRUE(Gadget::isSupported(function | kAdb | kControl)) << function;
        EXPECT_FALSE(Gadget::isSupported(function | kMtp | kPtp)) << function;
    }
    EXPECT_TRUE(Gadget::isSupported(kAdb));
    // RNDIS
    EXPECT_FALSE(Gadget::isSupported(1 << 5));
}

TEST_F(GadgetTest, SetFunctions) {
    EXPECT_EQ(gadget_.functions(), 0);
    ASSERT_TRUE(gadget_.setFunctions(kNcm | kAdb));
    EXPECT_EQ(gadget_.functions(), kNcm | kAdb);
    EXPECT_TRUE(linked("ncm.gs6"));
    EXPECT_TRUE(linked("ffs.adb"));
    EXPECT_EQ(get("g1/idProduct").substr(0, 6), "0x4eec");
    EXPECT_EQ(get("g1/bDeviceClass"), "0xef");

    put("g1/bDeviceClass", "\n");
    ASSERT_TRUE(gadget_.setFunctions(kMtp));
    EXPECT_EQ(gadget_.functions(), kMtp);
    EXPECT_FALSE(linked("ncm.gs6"));
    EXPECT_EQ(get("g1/idProduct").substr(0, 6), "0x4ee1");
    EXPECT_EQ(get("g1/bDeviceClass"), "0");

    EXPECT_FALSE(gadget_.setFunctions(kMtp | kPtp));
    EXPECT_EQ(gadget_.functions(), 0);
    EXPECT_TRUE(gadget_.setFunctions(0));
}

TEST_F(GadgetTest, ReadyOnceDescribed) {
    EXPECT_FALSE(gadget_.ready());
    ASSERT_TRUE(gadget_.setFunctions(kAdb | kControl));
    EXPECT_FALSE(gadget_.ready());
    put("ffs/adb/ep1", "");
    EXPECT_TRUE(gadget_.ready(kAdb));
    EXPECT_FALSE(gadget_.ready(kControl));
    EXPECT_FALSE(gadget_.ready());
    put("ffs/ctrl/ep1", "");
    EXPECT_TRUE(gadget_.ready());

    ASSERT_EQ(unlink(path("ffs/ctrl/ep1").c_str()), 0);
    EXPECT_TRUE(gadget_.removeFunction(kControl));
    EXPECT_EQ(gadget_.functions(), kAdb);
    EXPECT_TRUE(gadget_.ready());

    // The kernel drives this one itself
    ASSERT_TRUE(gadget_.setFunctions(kMidi));
    EXPECT_TRUE(gadget_.ready());
}

TEST_F(GadgetTest, Bind) {
    EXPECT_FALSE(gadget_.hasController());
    EXPECT_EQ(gadget_.speed(), std::nullopt);
    EXPECT_FALSE(gadget_.bound());
    // Nothing to do
    EXPECT_TRUE(gadget_.unbind());
    EXPECT_EQ(get("g1/UDC"), "\n");

    makeDirectory("udc/a600000.usb");
    put("udc/a600000.usb/current_speed", "high-speed\n");
    EXPECT_TRUE(gadget_.hasController());
    EXPECT_EQ(gadget_.speed(), "high-speed");
    EXPECT_TRUE(gadget_.bind());
    EXPECT_TRUE(gadget_.bound());
    EXPECT_TRUE(gadget_.unbind());
    EXPECT_FALSE(gadget_.bound());
}

}  // namespace
}  // namespace gts6lwifi::usb
