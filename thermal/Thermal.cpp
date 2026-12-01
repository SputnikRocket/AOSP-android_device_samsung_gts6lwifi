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

/*
 * The temperatures are the kernel's thermal zones (the SoC's sensors), typed
 * by their names; how hot each is against its own trip points gives its
 * throttling status: passive (the kernel starts cooling) severe, hot
 * critical, critical (the kernel shuts down) shutdown. The cooling devices
 * are the kernel's, with their current states. A poll tells the callbacks
 * when a zone's status changes.
 */

#define LOG_TAG "ThermalGts6lwifi"

#include "Thermal.h"

#include <dirent.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>

#include <android-base/logging.h>

namespace aidl::android::hardware::thermal::impl::gts6lwifi {

namespace {

constexpr char kThermalDir[] = "/sys/class/thermal/";
constexpr auto kPollInterval = std::chrono::seconds(10);

bool readString(const std::string& path, std::string* value) {
    std::ifstream file(path);

    if (!file || !std::getline(file, *value)) return false;
    return true;
}

bool readLong(const std::string& path, long* value) {
    std::string text;

    if (!readString(path, &text)) return false;
    char* end;
    *value = std::strtol(text.c_str(), &end, 10);
    return end != text.c_str();
}

// The entries of /sys/class/thermal starting with prefix
std::vector<std::string> entries(const std::string& prefix) {
    std::vector<std::string> names;
    std::unique_ptr<DIR, int (*)(DIR*)> dir(opendir(kThermalDir), closedir);

    if (!dir) return names;
    while (dirent* entry = readdir(dir.get())) {
        if (std::string(entry->d_name).rfind(prefix, 0) == 0) names.push_back(entry->d_name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool contains(const std::string& name, const char* part) {
    return name.find(part) != std::string::npos;
}

TemperatureType zoneType(const std::string& name) {
    if (contains(name, "cpu")) return TemperatureType::CPU;
    if (contains(name, "gpu")) return TemperatureType::GPU;
    if (contains(name, "battery") || contains(name, "bms")) return TemperatureType::BATTERY;
    if (contains(name, "skin") || contains(name, "quiet")) return TemperatureType::SKIN;
    if (contains(name, "npu")) return TemperatureType::NPU;
    if (contains(name, "modem") || contains(name, "mdm")) return TemperatureType::MODEM;
    if (contains(name, "camera")) return TemperatureType::CAMERA;
    if (contains(name, "wlan") || contains(name, "wifi")) return TemperatureType::WIFI;
    return TemperatureType::UNKNOWN;
}

CoolingType coolingType(const std::string& name) {
    if (contains(name, "cpu")) return CoolingType::CPU;
    if (contains(name, "gpu") || contains(name, "kgsl") || contains(name, "5000000"))
        return CoolingType::GPU;
    if (contains(name, "modem") || contains(name, "mdm")) return CoolingType::MODEM;
    if (contains(name, "npu")) return CoolingType::NPU;
    return CoolingType::COMPONENT;
}

// A thermal zone: its temperature, and where its trip points are (Celsius)
struct Zone {
    std::string name;
    TemperatureType type;
    float celsius;
    float passive = NAN, hot = NAN, critical = NAN;
};

std::vector<Zone> readZones() {
    std::vector<Zone> zones;

    for (const std::string& entry : entries("thermal_zone")) {
        const std::string dir = kThermalDir + entry + "/";
        Zone zone;
        long milli;

        if (!readString(dir + "type", &zone.name) || !readLong(dir + "temp", &milli)) continue;
        zone.type = zoneType(zone.name);
        zone.celsius = milli / 1000.0f;

        for (int i = 0;; i++) {
            const std::string trip = dir + "trip_point_" + std::to_string(i);
            std::string tripType;
            long tripMilli;

            if (!readString(trip + "_type", &tripType) || !readLong(trip + "_temp", &tripMilli))
                break;
            const float celsius = tripMilli / 1000.0f;
            float* slot = tripType == "passive"    ? &zone.passive
                          : tripType == "hot"      ? &zone.hot
                          : tripType == "critical" ? &zone.critical
                                                   : nullptr;
            // The lowest of each kind
            if (slot && (std::isnan(*slot) || celsius < *slot)) *slot = celsius;
        }
        zones.push_back(std::move(zone));
    }
    return zones;
}

ThrottlingSeverity severity(const Zone& zone) {
    if (!std::isnan(zone.critical) && zone.celsius >= zone.critical)
        return ThrottlingSeverity::SHUTDOWN;
    if (!std::isnan(zone.hot) && zone.celsius >= zone.hot) return ThrottlingSeverity::CRITICAL;
    if (!std::isnan(zone.passive) && zone.celsius >= zone.passive)
        return ThrottlingSeverity::SEVERE;
    return ThrottlingSeverity::NONE;
}

Temperature toTemperature(const Zone& zone) {
    Temperature temperature;

    temperature.type = zone.type;
    temperature.name = zone.name;
    temperature.value = zone.celsius;
    temperature.throttlingStatus = severity(zone);
    return temperature;
}

TemperatureThreshold toThreshold(const Zone& zone) {
    constexpr size_t kSeverities = static_cast<size_t>(ThrottlingSeverity::SHUTDOWN) + 1;
    TemperatureThreshold threshold;

    threshold.type = zone.type;
    threshold.name = zone.name;
    threshold.hotThrottlingThresholds.assign(kSeverities, NAN);
    threshold.coldThrottlingThresholds.assign(kSeverities, NAN);
    threshold.hotThrottlingThresholds[static_cast<size_t>(ThrottlingSeverity::SEVERE)] =
            zone.passive;
    threshold.hotThrottlingThresholds[static_cast<size_t>(ThrottlingSeverity::CRITICAL)] =
            zone.hot;
    threshold.hotThrottlingThresholds[static_cast<size_t>(ThrottlingSeverity::SHUTDOWN)] =
            zone.critical;
    return threshold;
}

std::vector<CoolingDevice> readCoolingDevices() {
    std::vector<CoolingDevice> devices;

    for (const std::string& entry : entries("cooling_device")) {
        const std::string dir = kThermalDir + entry + "/";
        CoolingDevice device;
        long state;

        if (!readString(dir + "type", &device.name) || !readLong(dir + "cur_state", &state))
            continue;
        device.type = coolingType(device.name);
        device.value = state;
        devices.push_back(std::move(device));
    }
    return devices;
}

}  // namespace

Thermal::Thermal() : mPoller(&Thermal::poll, this) {}

Thermal::~Thermal() {
    {
        std::lock_guard<std::mutex> lock(mLock);
        mQuit = true;
    }
    mCondition.notify_all();
    mPoller.join();
}

// Tells the callbacks about the zones whose throttling status changed
void Thermal::poll() {
    std::unique_lock<std::mutex> lock(mLock);

    while (!mCondition.wait_for(lock, kPollInterval, [this] { return mQuit; })) {
        if (mCallbacks.empty()) continue;

        const std::vector<Callback> callbacks = mCallbacks;
        std::vector<Temperature> changed;
        for (const Zone& zone : readZones()) {
            const ThrottlingSeverity now = severity(zone);
            auto [last, added] = mLastSeverity.try_emplace(zone.name, now);
            if (!added && last->second != now) changed.push_back(toTemperature(zone));
            last->second = now;
        }
        if (changed.empty()) continue;

        lock.unlock();
        for (const Temperature& temperature : changed) {
            for (const Callback& callback : callbacks) {
                if (!callback.filtered || callback.type == temperature.type)
                    (void)callback.callback->notifyThrottling(temperature);
            }
        }
        lock.lock();
    }
}

ndk::ScopedAStatus Thermal::getCoolingDevices(std::vector<CoolingDevice>* out_devices) {
    *out_devices = readCoolingDevices();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Thermal::getCoolingDevicesWithType(CoolingType in_type,
                                                      std::vector<CoolingDevice>* out_devices) {
    out_devices->clear();
    for (CoolingDevice& device : readCoolingDevices()) {
        if (device.type == in_type) out_devices->push_back(std::move(device));
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Thermal::getTemperatures(std::vector<Temperature>* out_temperatures) {
    out_temperatures->clear();
    for (const Zone& zone : readZones()) out_temperatures->push_back(toTemperature(zone));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Thermal::getTemperaturesWithType(TemperatureType in_type,
                                                    std::vector<Temperature>* out_temperatures) {
    out_temperatures->clear();
    for (const Zone& zone : readZones()) {
        if (zone.type == in_type) out_temperatures->push_back(toTemperature(zone));
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Thermal::getTemperatureThresholds(
        std::vector<TemperatureThreshold>* out_temperatureThresholds) {
    out_temperatureThresholds->clear();
    for (const Zone& zone : readZones()) out_temperatureThresholds->push_back(toThreshold(zone));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Thermal::getTemperatureThresholdsWithType(
        TemperatureType in_type, std::vector<TemperatureThreshold>* out_temperatureThresholds) {
    out_temperatureThresholds->clear();
    for (const Zone& zone : readZones()) {
        if (zone.type == in_type) out_temperatureThresholds->push_back(toThreshold(zone));
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Thermal::registerThermalChangedCallback(
        const std::shared_ptr<IThermalChangedCallback>& in_callback) {
    if (!in_callback) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);

    std::lock_guard<std::mutex> lock(mLock);
    mCallbacks.push_back({in_callback, false, TemperatureType::UNKNOWN});
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Thermal::registerThermalChangedCallbackWithType(
        const std::shared_ptr<IThermalChangedCallback>& in_callback, TemperatureType in_type) {
    if (!in_callback) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);

    std::lock_guard<std::mutex> lock(mLock);
    mCallbacks.push_back({in_callback, true, in_type});
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Thermal::unregisterThermalChangedCallback(
        const std::shared_ptr<IThermalChangedCallback>& in_callback) {
    if (!in_callback) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);

    std::lock_guard<std::mutex> lock(mLock);
    const auto end = std::remove_if(mCallbacks.begin(), mCallbacks.end(), [&](const Callback& c) {
        return c.callback->asBinder() == in_callback->asBinder();
    });
    if (end == mCallbacks.end()) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    mCallbacks.erase(end, mCallbacks.end());
    return ndk::ScopedAStatus::ok();
}

// Cooling devices' changes aren't reported: their callbacks are only kept
ndk::ScopedAStatus Thermal::registerCoolingDeviceChangedCallbackWithType(
        const std::shared_ptr<ICoolingDeviceChangedCallback>& in_callback, CoolingType) {
    if (!in_callback) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);

    std::lock_guard<std::mutex> lock(mLock);
    mCoolingCallbacks.push_back(in_callback);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Thermal::unregisterCoolingDeviceChangedCallback(
        const std::shared_ptr<ICoolingDeviceChangedCallback>& in_callback) {
    if (!in_callback) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);

    std::lock_guard<std::mutex> lock(mLock);
    const auto end = std::remove_if(
            mCoolingCallbacks.begin(), mCoolingCallbacks.end(),
            [&](const auto& c) { return c->asBinder() == in_callback->asBinder(); });
    if (end == mCoolingCallbacks.end())
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    mCoolingCallbacks.erase(end, mCoolingCallbacks.end());
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Thermal::forecastSkinTemperature(int32_t, float*) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

}  // namespace aidl::android::hardware::thermal::impl::gts6lwifi
