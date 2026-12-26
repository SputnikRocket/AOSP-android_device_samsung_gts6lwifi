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

#define LOG_TAG "sensors-grip"

#include "GripSensor.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/iio/events.h>
#include <linux/iio/types.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <optional>

#include <android-base/file.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>
#include <log/log.h>

namespace gts6lwifi::sensors {

using ::android::base::ParseInt;
using ::android::base::ReadFileToString;
using ::android::base::StartsWith;
using ::android::base::Trim;
using ::android::base::unique_fd;
using ::android::base::WriteStringToFile;

namespace {

constexpr char kDevices[] = "/sys/bus/iio/devices";
constexpr char kDriverName[] = "a96t356";

std::string ReadString(const std::string& path) {
    std::string content;
    if (!ReadFileToString(path, &content)) return "";
    return Trim(content);
}

std::optional<int> ReadInt(const std::string& path) {
    int value;
    if (!ParseInt(ReadString(path), &value)) {
        ALOGE("Can't read %s: %s", path.c_str(), strerror(errno));
        return std::nullopt;
    }
    return value;
}

bool Write(const std::string& path, const char* value) {
    if (WriteStringToFile(value, path)) return true;
    ALOGE("Can't write %s to %s: %s", value, path.c_str(), strerror(errno));
    return false;
}

std::string ChannelAttribute(size_t channel, const char* attribute) {
    return "in_proximity" + std::to_string(channel) + "_" + attribute;
}

// The descriptor an IIO device's events are read from; its character device
// needn't stay open
unique_fd OpenEvents(const std::string& device) {
    const std::string path = "/dev/" + device;
    unique_fd device_fd(open(path.c_str(), O_RDONLY | O_CLOEXEC));
    int event_fd = -1;
    if (!device_fd.ok() || ioctl(device_fd.get(), IIO_GET_EVENT_FD_IOCTL, &event_fd) < 0) {
        ALOGE("Can't read the events of %s: %s", path.c_str(), strerror(errno));
        return {};
    }
    fcntl(event_fd, F_SETFL, fcntl(event_fd, F_GETFL) | O_NONBLOCK);
    return unique_fd(event_fd);
}

}  // namespace

std::vector<GripSensor> GripSensor::FindAll() {
    std::vector<GripSensor> sensors;
    std::unique_ptr<DIR, decltype(&closedir)> dir(opendir(kDevices), closedir);
    if (!dir) {
        ALOGE("Can't list %s: %s", kDevices, strerror(errno));
        return sensors;
    }
    while (const dirent* entry = readdir(dir.get())) {
        const std::string device = entry->d_name;
        const std::string path = std::string(kDevices) + "/" + device;
        if (!StartsWith(device, "iio:device") || ReadString(path + "/name") != kDriverName)
            continue;
        unique_fd event_fd = OpenEvents(device);
        if (!event_fd.ok()) continue;
        sensors.push_back(GripSensor(path, ReadString(path + "/label"), std::move(event_fd)));
    }
    std::sort(sensors.begin(), sensors.end(),
              [](const auto& a, const auto& b) { return a.label_ < b.label_; });
    return sensors;
}

bool GripSensor::SetEnabled(bool enabled) {
    // What came before is of no interest
    if (enabled) ReadEvents();

    bool ok = true;
    for (size_t i = 0; i < kChannels; i++)
        ok &= Write(path_ + "/events/" + ChannelAttribute(i, "thresh_either_en"),
                    enabled ? "1" : "0");
    if (!enabled) return ok;
    if (ok && ReadState()) return true;
    SetEnabled(false);
    return false;
}

// The state by the sensor's measurements and thresholds: it only sends
// changes
bool GripSensor::ReadState() {
    for (size_t i = 0; i < kChannels; i++) {
        std::optional<int> value = ReadInt(path_ + "/" + ChannelAttribute(i, "raw"));
        std::optional<int> threshold =
                ReadInt(path_ + "/events/" + ChannelAttribute(i, "thresh_falling_value"));
        if (!value || !threshold) return false;
        near_[i] = *value > *threshold;
    }
    return true;
}

bool GripSensor::ReadEvents() {
    const Near before = near_;
    iio_event_data event;
    while (TEMP_FAILURE_RETRY(read(event_fd_.get(), &event, sizeof(event))) == sizeof(event)) {
        const size_t channel = IIO_EVENT_CODE_EXTRACT_CHAN(event.id);
        if (channel >= kChannels) continue;
        // The distance falls when something comes close
        near_[channel] = IIO_EVENT_CODE_EXTRACT_DIR(event.id) == IIO_EV_DIR_FALLING;
    }
    return near_ != before;
}

bool GripSensor::Calibrate() {
    return Write(path_ + "/in_proximity_calibrate", "1");
}

}  // namespace gts6lwifi::sensors
