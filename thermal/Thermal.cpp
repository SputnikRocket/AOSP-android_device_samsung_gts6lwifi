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
 * The temperatures are the kernel's thermal zones (the SoC's sensors, the
 * board's thermistors and the battery's), typed by their names; how hot each
 * is against its own trip points gives its throttling status: passive (the
 * kernel starts cooling) severe, hot critical, critical (the kernel shuts
 * down) shutdown. Besides them, the skin temperature, which Android throttles
 * by, is estimated from the thermistors, which stock's thermal HAL reads
 * too. The cooling devices are the kernel's, with their current states. A
 * poll tells the callbacks when a temperature's status changes.
 */

#define LOG_TAG "ThermalGts6lwifi"

#include "Thermal.h"

#include <dirent.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <optional>

#include <android-base/logging.h>

namespace aidl::android::hardware::thermal::impl::gts6lwifi {

namespace {

constexpr char kThermalDir[] = "/sys/class/thermal/";
constexpr auto kPollInterval = std::chrono::seconds(10);
constexpr size_t kSeverities = static_cast<size_t>(ThrottlingSeverity::SHUTDOWN) + 1;

// The board's thermistors' zones (see the kernel's device tree)
constexpr char kApZone[] = "ap-thermal";
constexpr char kChargerZone[] = "charger-thermal";
constexpr char kPaZone[] = "pa-thermal";

// The skin temperature, front and back, as weighted averages of the
// thermistors' and the battery's temperatures (Celsius), and where its
// throttling starts: the model of LineageOS's device tree for the LTE model
// (gts6l, configs/thermal/thermal_info_config.json). The thresholds are
// those of stock's thermal policy, by that tree's notes; where the weights
// come from, it doesn't say. The skin is the hotter side.
struct SkinModel {
    float ap, battery, charger, pa, offset;
};
constexpr SkinModel kSkinFront = {0.297681f, 0.213250f, -0.002795f, 0.407237f, 2.8801f};
constexpr SkinModel kSkinBack = {0.276954f, 0.371262f, 0.062073f, 0.213835f, 2.3138f};
constexpr float kSkinModerate = 41, kSkinSevere = 43, kSkinHysteresis = 2;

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
    if (name == kApZone) return TemperatureType::SOC;
    if (name == kPaZone) return TemperatureType::POWER_AMPLIFIER;
    if (contains(name, "cpu")) return TemperatureType::CPU;
    if (contains(name, "gpu")) return TemperatureType::GPU;
    // The power supply's zone, named after its driver
    if (contains(name, "battery") || contains(name, "bms") || contains(name, "fuel-gauge"))
        return TemperatureType::BATTERY;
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

constexpr std::array<float, kSeverities> kNoThresholds = [] {
    std::array<float, kSeverities> thresholds;
    thresholds.fill(std::numeric_limits<float>::quiet_NaN());
    return thresholds;
}();

// A temperature: a thermal zone's or the skin's, and where each of its
// throttling statuses starts (Celsius). Once there, a status lasts until the
// temperature is the hysteresis below where it starts.
struct Zone {
    std::string name;
    TemperatureType type;
    float celsius;
    std::array<float, kSeverities> hot = kNoThresholds;
    float hysteresis = 0;
};

size_t slot(ThrottlingSeverity severity) {
    return static_cast<size_t>(severity);
}

// The status a trip point's kind starts
ThrottlingSeverity tripSeverity(const std::string& kind) {
    if (kind == "passive") return ThrottlingSeverity::SEVERE;
    if (kind == "hot") return ThrottlingSeverity::CRITICAL;
    if (kind == "critical") return ThrottlingSeverity::SHUTDOWN;
    return ThrottlingSeverity::NONE;
}

const Zone* find(const std::vector<Zone>& zones, const std::string& name) {
    const auto it = std::find_if(zones.begin(), zones.end(),
                                 [&](const Zone& zone) { return zone.name == name; });
    return it == zones.end() ? nullptr : &*it;
}

// From the board's thermistors and the battery, if they are all there
std::optional<Zone> estimateSkin(const std::vector<Zone>& zones) {
    const Zone* ap = find(zones, kApZone);
    const Zone* charger = find(zones, kChargerZone);
    const Zone* pa = find(zones, kPaZone);
    const auto battery = std::find_if(zones.begin(), zones.end(), [](const Zone& zone) {
        return zone.type == TemperatureType::BATTERY;
    });
    if (!ap || !charger || !pa || battery == zones.end()) return std::nullopt;

    const auto estimate = [&](const SkinModel& model) {
        return model.ap * ap->celsius + model.battery * battery->celsius +
               model.charger * charger->celsius + model.pa * pa->celsius + model.offset;
    };
    Zone skin;
    skin.name = "skin";
    skin.type = TemperatureType::SKIN;
    skin.celsius = std::max(estimate(kSkinFront), estimate(kSkinBack));
    skin.hot[slot(ThrottlingSeverity::MODERATE)] = kSkinModerate;
    skin.hot[slot(ThrottlingSeverity::SEVERE)] = kSkinSevere;
    skin.hysteresis = kSkinHysteresis;
    return skin;
}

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
            const ThrottlingSeverity starts = tripSeverity(tripType);
            if (starts == ThrottlingSeverity::NONE) continue;
            // The lowest of each kind
            const float celsius = tripMilli / 1000.0f;
            float& start = zone.hot[slot(starts)];
            if (std::isnan(start) || celsius < start) start = celsius;
        }
        zones.push_back(std::move(zone));
    }
    if (std::optional<Zone> skin = estimateSkin(zones)) zones.push_back(std::move(*skin));
    return zones;
}

ThrottlingSeverity severity(const Zone& zone, ThrottlingSeverity previous) {
    for (size_t i = kSeverities - 1; i > 0; i--) {
        float start = zone.hot[i];
        if (std::isnan(start)) continue;
        if (slot(previous) >= i) start -= zone.hysteresis;
        if (zone.celsius >= start) return static_cast<ThrottlingSeverity>(i);
    }
    return ThrottlingSeverity::NONE;
}

Temperature toTemperature(const Zone& zone, ThrottlingSeverity status) {
    Temperature temperature;

    temperature.type = zone.type;
    temperature.name = zone.name;
    temperature.value = zone.celsius;
    temperature.throttlingStatus = status;
    return temperature;
}

TemperatureThreshold toThreshold(const Zone& zone) {
    TemperatureThreshold threshold;

    threshold.type = zone.type;
    threshold.name = zone.name;
    threshold.hotThrottlingThresholds.assign(zone.hot.begin(), zone.hot.end());
    threshold.coldThrottlingThresholds.assign(kSeverities, NAN);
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

// The temperature's throttling status at the last poll
ThrottlingSeverity Thermal::lastSeverity(const std::string& name) {
    std::lock_guard<std::mutex> lock(mLock);
    const auto last = mLastSeverity.find(name);
    return last == mLastSeverity.end() ? ThrottlingSeverity::NONE : last->second;
}

// Keeps the temperatures' throttling statuses, and tells the callbacks about
// those that changed
void Thermal::poll() {
    std::unique_lock<std::mutex> lock(mLock);

    while (!mCondition.wait_for(lock, kPollInterval, [this] { return mQuit; })) {
        const std::vector<Callback> callbacks = mCallbacks;
        std::vector<Temperature> changed;
        for (const Zone& zone : readZones()) {
            auto [last, added] = mLastSeverity.try_emplace(zone.name, ThrottlingSeverity::NONE);
            const ThrottlingSeverity now = severity(zone, last->second);
            if (!added && last->second != now) changed.push_back(toTemperature(zone, now));
            last->second = now;
        }
        if (changed.empty() || callbacks.empty()) continue;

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
    for (const Zone& zone : readZones()) {
        const ThrottlingSeverity status = severity(zone, lastSeverity(zone.name));
        out_temperatures->push_back(toTemperature(zone, status));
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Thermal::getTemperaturesWithType(TemperatureType in_type,
                                                    std::vector<Temperature>* out_temperatures) {
    out_temperatures->clear();
    for (const Zone& zone : readZones()) {
        if (zone.type != in_type) continue;
        const ThrottlingSeverity status = severity(zone, lastSeverity(zone.name));
        out_temperatures->push_back(toTemperature(zone, status));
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
