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

#include "Gadget.h"

#include <unistd.h>

#include <cerrno>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/strings.h>

namespace gts6lwifi::usb {
namespace {

using ::android::base::ReadFileToString;
using ::android::base::Readlink;
using ::android::base::Trim;
using ::android::base::WriteStringToFd;

constexpr char kController[] = "a600000.usb";
constexpr char kConfiguration[] = "/configs/b.1/";

struct FunctionInfo {
    int64_t function;
    // Its directory in configfs
    const char* name;
    // For a function that userspace drives, its directory in functionfs
    const char* functionfs;
};

// In the order of their interfaces
constexpr FunctionInfo kFunctions[] = {
        {kMtp, "ffs.mtp", "mtp"},      {kPtp, "ffs.ptp", "ptp"},
        {kMidi, "midi.gs5", nullptr},  {kNcm, "ncm.gs6", nullptr},
        {kUvc, "uvc.0", nullptr},      {kAccessory, "ffs.aoa", "aoa"},
        {kControl, "ffs.ctrl", "ctrl"}, {kAdb, "ffs.adb", "adb"},
};

struct Product {
    int64_t functions;
    // Google's product ids, which adb and drivers know
    const char* id;
    const char* id_with_adb;
    // It has functions of more than one interface, each group of which an
    // interface association descriptor holds together
    bool associations;
};

constexpr Product kProducts[] = {
        {kMtp, "0x4ee1", "0x4ee2", false},       {kPtp, "0x4ee5", "0x4ee6", false},
        {0, nullptr, "0x4ee7", false},           {kMidi, "0x4ee8", "0x4ee9", false},
        {kNcm, "0x4eeb", "0x4eec", true},        {kUvc, "0x4eed", "0x4eee", true},
        {kAccessory, "0x2d00", "0x2d01", false},
};

// The product id for |functions|, and null for what doesn't go together
const Product* findProduct(int64_t functions, const char** id) {
    for (const Product& product : kProducts) {
        if (product.functions != (functions & ~(kAdb | kControl))) continue;
        *id = functions & kAdb ? product.id_with_adb : product.id;
        return *id != nullptr ? &product : nullptr;
    }
    return nullptr;
}

}  // namespace

Gadget::Gadget(const std::string& configfs, const std::string& functionfs,
               const std::string& controllers)
    : configfs_(configfs),
      functionfs_(functionfs + "/"),
      controller_(controllers + "/" + kController) {}

bool Gadget::isSupported(int64_t functions) {
    const char* id;
    return findProduct(functions, &id) != nullptr;
}

std::vector<std::string> Gadget::controlFiles() const {
    std::vector<std::string> files;
    for (const FunctionInfo& info : kFunctions) {
        if (info.functionfs == nullptr) continue;
        files.push_back(functionfs_ + info.functionfs + "/ep0");
    }
    return files;
}

int64_t Gadget::functions() const {
    int64_t functions = 0;
    for (const FunctionInfo& info : kFunctions) {
        std::string target;
        if (Readlink(configfs_ + kConfiguration + info.name, &target)) functions |= info.function;
    }
    return functions;
}

bool Gadget::setFunctions(int64_t functions) const {
    if (!unbind()) return false;
    for (const FunctionInfo& info : kFunctions) {
        if (!removeFunction(info.function)) return false;
    }
    if (functions == 0) return true;

    const char* id;
    const Product* product = findProduct(functions, &id);
    if (product == nullptr) return false;

    // Windows only looks for associations in a device of this class
    // (Miscellaneous, Common Class, Interface Association). It finds its own
    // drivers for the rest by Microsoft's descriptors ("os_desc").
    if (!write("/idVendor", "0x18d1") || !write("/idProduct", id) ||
        !write("/bDeviceClass", product->associations ? "0xef" : "0") ||
        !write("/bDeviceSubClass", product->associations ? "0x02" : "0") ||
        !write("/bDeviceProtocol", product->associations ? "0x01" : "0") ||
        !write("/os_desc/use", "1")) {
        return false;
    }

    for (const FunctionInfo& info : kFunctions) {
        if (!(functions & info.function)) continue;
        const std::string target = configfs_ + "/functions/" + info.name;
        const std::string link = configfs_ + kConfiguration + info.name;
        if (symlink(target.c_str(), link.c_str()) != 0) {
            PLOG(ERROR) << "Cannot link " << info.name;
            return false;
        }
    }
    return true;
}

bool Gadget::removeFunction(int64_t function) const {
    for (const FunctionInfo& info : kFunctions) {
        if (info.function != function) continue;
        const std::string link = configfs_ + kConfiguration + info.name;
        if (unlink(link.c_str()) != 0 && errno != ENOENT) {
            PLOG(ERROR) << "Cannot unlink " << info.name;
            return false;
        }
    }
    return true;
}

bool Gadget::ready() const {
    const int64_t functions = this->functions();
    for (const FunctionInfo& info : kFunctions) {
        if ((functions & info.function) && !ready(info.function)) return false;
    }
    return functions != 0;
}

bool Gadget::ready(int64_t function) const {
    for (const FunctionInfo& info : kFunctions) {
        if (info.function != function || info.functionfs == nullptr) continue;
        // The kernel makes the endpoints out of the descriptors
        return access((functionfs_ + info.functionfs + "/ep1").c_str(), F_OK) == 0;
    }
    return true;
}

bool Gadget::hasController() const {
    return access(controller_.c_str(), F_OK) == 0;
}

bool Gadget::bound() const {
    std::string controller;
    return ReadFileToString(configfs_ + "/UDC", &controller) && Trim(controller) == kController;
}

bool Gadget::bind() const {
    return write("/UDC", kController);
}

bool Gadget::unbind() const {
    // The kernel refuses when it isn't bound
    return !bound() || write("/UDC", "none");
}

std::optional<std::string> Gadget::speed() const {
    std::string speed;
    if (!ReadFileToString(controller_ + "/current_speed", &speed)) return std::nullopt;
    return Trim(speed);
}

bool Gadget::write(const std::string& file, const std::string& value) const {
    // Not WriteStringToFile(), which would create or truncate the file
    const ::android::base::unique_fd fd(open((configfs_ + file).c_str(), O_WRONLY | O_CLOEXEC));
    if (fd.ok() && WriteStringToFd(value, fd)) return true;
    PLOG(ERROR) << "Cannot write " << value << " to " << file;
    return false;
}

}  // namespace gts6lwifi::usb
