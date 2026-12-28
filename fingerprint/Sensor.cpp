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

#define LOG_TAG "gts6lwifi-fingerprint-sensor"

#include "Sensor.h"

#include <fcntl.h>
#include <linux/gpio.h>
#include <sys/ioctl.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <thread>

#include <android-base/logging.h>

using namespace std::chrono_literals;

namespace gts6lwifi {

using ::android::base::unique_fd;

namespace {

// The chip is the device tree's "fingerprint" node, with these lines
constexpr char kChipDirectory[] = "/sys/devices/platform/fingerprint";
constexpr std::string_view kPowerLine = "power";
constexpr std::string_view kResetLine = "reset";

constexpr uint64_t kPowerBit = 1 << 0;
constexpr uint64_t kResetBit = 1 << 1;

// As stock's driver waits
constexpr auto kSupplyTime = 2100us;
constexpr auto kStartTime = 1100us;
constexpr auto kResetTime = 1050us;

unique_fd openChip() {
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(kChipDirectory, error)) {
        const std::string name = entry.path().filename();
        if (!name.starts_with("gpiochip")) continue;
        unique_fd chip(
                TEMP_FAILURE_RETRY(::open(("/dev/" + name).c_str(), O_RDWR | O_CLOEXEC)));
        if (chip.ok()) return chip;
        PLOG(ERROR) << "can't open " << name;
    }
    return {};
}

bool hasName(int chip, uint32_t offset, std::string_view name) {
    gpio_v2_line_info info = {};
    info.offset = offset;
    return ioctl(chip, GPIO_V2_GET_LINEINFO_IOCTL, &info) == 0 && name == info.name;
}

}  // namespace

std::unique_ptr<Sensor> GpioSensor::open() {
    const unique_fd chip = openChip();
    if (!chip.ok() || !hasName(chip.get(), 0, kPowerLine) || !hasName(chip.get(), 1, kResetLine)) {
        LOG(ERROR) << "the sensor's GPIO chip isn't there";
        return nullptr;
    }

    // Off to begin with, with the reset line asserted
    gpio_v2_line_request request = {};
    request.offsets[0] = 0;
    request.offsets[1] = 1;
    request.num_lines = 2;
    strlcpy(request.consumer, "fingerprint", sizeof(request.consumer));
    request.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
    request.config.num_attrs = 1;
    request.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
    request.config.attrs[0].attr.values = kResetBit;
    request.config.attrs[0].mask = kPowerBit | kResetBit;
    if (ioctl(chip.get(), GPIO_V2_GET_LINE_IOCTL, &request) != 0) {
        PLOG(ERROR) << "can't get the sensor's lines";
        return nullptr;
    }
    return std::unique_ptr<Sensor>(new GpioSensor(unique_fd(request.fd)));
}

GpioSensor::~GpioSensor() {
    powerOff();
}

bool GpioSensor::set(bool power, bool reset) {
    gpio_v2_line_values values = {
            .bits = (power ? kPowerBit : 0) | (reset ? kResetBit : 0),
            .mask = kPowerBit | kResetBit,
    };
    if (ioctl(mLines.get(), GPIO_V2_LINE_SET_VALUES_IOCTL, &values) == 0) return true;
    PLOG(ERROR) << "can't set the sensor's lines";
    return false;
}

bool GpioSensor::powerOn() {
    if (!set(true, true)) return false;
    std::this_thread::sleep_for(kSupplyTime);
    if (!set(true, false)) return false;
    std::this_thread::sleep_for(kStartTime);
    return true;
}

void GpioSensor::powerOff() {
    // The reset line first, as in stock's driver
    set(true, true);
    set(false, true);
}

bool GpioSensor::reset() {
    if (!set(true, true)) return false;
    std::this_thread::sleep_for(kResetTime);
    return set(true, false);
}

}  // namespace gts6lwifi
