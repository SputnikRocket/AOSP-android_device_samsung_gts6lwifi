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

#define LOG_TAG "sensors-spen"

#include "SPen.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <memory>

#include <android-base/file.h>
#include <android-base/strings.h>
#include <log/log.h>

namespace gts6lwifi::sensors {

using ::android::base::ReadFileToString;
using ::android::base::Trim;
using ::android::base::unique_fd;
using ::android::base::WriteStringToFile;

namespace {

// The pen's battery, and the digitizer it belongs to
constexpr char kStatus[] = "/sys/class/power_supply/wacom-w9000-pen/status";
constexpr char kChargeBehaviour[] = "/sys/class/power_supply/wacom-w9000-pen/charge_behaviour";
constexpr char kWakeup[] = "/sys/class/power_supply/wacom-w9000-pen/device/power/wakeup";

using SwitchBits = unsigned long;
constexpr SwitchBits kPenInserted = 1UL << SW_PEN_INSERTED;
static_assert(SW_PEN_INSERTED < 8 * sizeof(SwitchBits));

// Only the switch's events: not each of the pen's positions
bool MaskEvents(int fd) {
    SwitchBits codes = kPenInserted;
    unsigned char none[KEY_CNT / 8] = {};
    for (unsigned int type : {EV_KEY, EV_ABS, EV_MSC, EV_SW}) {
        input_mask mask = {};
        mask.type = type;
        mask.codes_size = type == EV_SW ? sizeof(codes) : sizeof(none);
        mask.codes_ptr = type == EV_SW ? reinterpret_cast<uintptr_t>(&codes)
                                       : reinterpret_cast<uintptr_t>(none);
        if (ioctl(fd, EVIOCSMASK, &mask) < 0) return false;
    }
    return true;
}

unique_fd OpenSwitch() {
    std::unique_ptr<DIR, decltype(&closedir)> dir(opendir("/dev/input"), closedir);
    if (!dir) {
        ALOGE("Can't list /dev/input: %s", strerror(errno));
        return {};
    }
    while (const dirent* entry = readdir(dir.get())) {
        if (strncmp(entry->d_name, "event", 5) != 0) continue;
        const std::string path = std::string("/dev/input/") + entry->d_name;
        unique_fd fd(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
        SwitchBits switches = 0;
        if (!fd.ok() || ioctl(fd.get(), EVIOCGBIT(EV_SW, sizeof(switches)), &switches) < 0 ||
            !(switches & kPenInserted))
            continue;
        if (!MaskEvents(fd.get())) ALOGW("Can't mask the pen's events: %s", strerror(errno));
        return fd;
    }
    return {};
}

int WriteSysfs(const char* path, const char* value) {
    if (WriteStringToFile(value, path)) return 0;
    const int error = errno;
    ALOGE("Can't write %s to %s: %s", value, path, strerror(error));
    return error;
}

}  // namespace

SPen::SPen() : switch_fd_(OpenSwitch()) {
    if (ok()) ReadState();
}

bool SPen::ReadState() {
    SwitchBits switches = 0;
    if (ioctl(switch_fd_.get(), EVIOCGSW(sizeof(switches)), &switches) < 0) {
        ALOGE("Can't read the pen's switch: %s", strerror(errno));
        return false;
    }
    attached_ = switches & kPenInserted;
    return true;
}

bool SPen::IsNearScreen() const {
    unsigned char keys[KEY_CNT / 8] = {};
    const auto pressed = [&keys](int key) { return (keys[key / 8] & (1 << (key % 8))) != 0; };
    return ioctl(switch_fd_.get(), EVIOCGKEY(sizeof(keys)), keys) >= 0 &&
           (pressed(BTN_TOOL_PEN) || pressed(BTN_TOOL_RUBBER));
}

bool SPen::ReadEvents() {
    const bool was_attached = attached_;
    bool dropped = false;
    input_event event;
    ssize_t size;
    while ((size = TEMP_FAILURE_RETRY(read(switch_fd_.get(), &event, sizeof(event)))) ==
           sizeof(event)) {
        if (event.type == EV_SW && event.code == SW_PEN_INSERTED) attached_ = event.value != 0;
        if (event.type == EV_SYN && event.code == SYN_DROPPED) dropped = true;
    }
    if (size == 0 || (size < 0 && errno != EAGAIN)) {
        ALOGE("The pen's switch is gone: %s", strerror(errno));
        switch_fd_.reset();
        return false;
    }
    if (dropped) ReadState();
    return attached_ != was_attached;
}

int SPen::GetCharging(bool* charging) {
    std::string status;
    if (!ReadFileToString(kStatus, &status)) return errno;
    *charging = Trim(status) == "Charging";
    return 0;
}

int SPen::SetChargingAllowed(bool allowed) {
    return WriteSysfs(kChargeBehaviour, allowed ? "auto" : "inhibit-charge");
}

int SPen::SetWakeupAllowed(bool allowed) {
    const char* const value = allowed ? "enabled" : "disabled";
    std::string current;
    // Even if it is enabled, the kernel would make a wakeup source to do so, and
    // announce that it comes and goes
    if (ReadFileToString(kWakeup, &current) && Trim(current) == value) return 0;
    return WriteSysfs(kWakeup, value);
}

}  // namespace gts6lwifi::sensors
