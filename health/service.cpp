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

// The health HAL: AOSP's (hardware/interfaces/health/aidl/default), which
// reads the power supplies, with what the kernel doesn't do:
//  - the battery's charge cycles, counted (CycleCounter.h), and stock's
//    from before, if it left any (BatteryAge.h);
//  - stock's ageing compensation (BatteryAge.h);
//  - the battery's full charge, measured, for its health (CapacityEstimator.h);
//  - how long the charge still takes (ChargeTime.h);
//  - stock's charge limit, as Android's long life charging policy
//    (ChargeLimit.h);
//  - which supply Android calls what: a wall charger, and a dock.
// The kernel reports the rest: the fuel gauge the level, voltage, current,
// temperature and health, the MUIC whether a charger is plugged in, and
// which kind, and the charger whether it is done.

#include <chrono>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include <android-base/chrono_utils.h>
#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/strings.h>
#include <health-impl/ChargerUtils.h>
#include <health-impl/Health.h>
#include <health/utils.h>

#include "BatteryAge.h"
#include "CapacityEstimator.h"
#include "ChargeLimit.h"
#include "ChargeTime.h"
#include "CycleCounter.h"

namespace aidl::android::hardware::health::gts6lwifi {
namespace {

// Created by init (android.hardware.health-service.gts6lwifi.rc)
constexpr char kCyclesPath[] = "/data/vendor/health/cycles";
constexpr char kChargeLimitPath[] = "/data/vendor/health/charge_limit";
constexpr char kCapacityPath[] = "/data/vendor/health/capacity";

// Samsung's EFS partition, mounted read-only
constexpr char kStockCyclesPath[] = "/mnt/vendor/sec_efs/FactoryApp/batt_discharge_level";

// The charger driver's: its health, whether it is done, its float voltage,
// and whether it may charge
constexpr char kChargerHealthPath[] = "/sys/class/power_supply/sm5705-charger/health";
constexpr char kChargerStatusPath[] = "/sys/class/power_supply/sm5705-charger/status";
constexpr char kChargeVoltagePath[] =
        "/sys/class/power_supply/sm5705-charger/constant_charge_voltage";
constexpr char kChargeBehaviourPath[] = "/sys/class/power_supply/sm5705-charger/charge_behaviour";

// The MUIC's port detection (BC1.2): the type in brackets, e.g.
// "Unknown SDP [DCP] CDP"
constexpr char kUsbTypePath[] = "/sys/class/power_supply/sm5705-usb/usb_type";

// How often the tablet wakes up in suspend for the battery's state, on
// battery: stock's hour, rather than AOSP's ten minutes. The fuel gauge wakes
// it for a low level or voltage.
constexpr int kSuspendedIntervalSeconds = 3600;

// The port types of a wall charger rather than a computer's port
bool IsWallCharger(const std::string& usb_types) {
    const size_t begin = usb_types.find('[');
    const size_t end = usb_types.find(']', begin);
    if (begin == std::string::npos || end == std::string::npos) return false;

    const std::string_view type = std::string_view(usb_types).substr(begin + 1, end - begin - 1);
    return type == "DCP" || type == "ACA" || type == "C" || type == "PD" || type == "PD_PPS";
}

// What the HAL adds; none in charger mode, without /data
struct BatteryFeatures {
    std::unique_ptr<CycleCounter> cycles;
    int stock_cycles = 0;
    std::unique_ptr<AgeCompensation> age;
    std::unique_ptr<CapacityEstimator> capacity;
    std::unique_ptr<ChargeLimit> limit;
};

bool ChargerDone() {
    std::string status;
    return ::android::base::ReadFileToString(kChargerStatusPath, &status) &&
           ::android::base::Trim(status) == "Full";
}

bool ChargerOverVoltage() {
    std::string health;
    return ::android::base::ReadFileToString(kChargerHealthPath, &health) &&
           ::android::base::Trim(health) == "Over voltage";
}

int64_t BoottimeNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   ::android::base::boot_clock::now().time_since_epoch())
            .count();
}

class Health : public ::aidl::android::hardware::health::Health {
  public:
    Health(std::unique_ptr<healthd_config> config, BatteryFeatures features)
        : ::aidl::android::hardware::health::Health("default", std::move(config)),
          cycles_(std::move(features.cycles)),
          stock_cycles_(features.stock_cycles),
          age_(std::move(features.age)),
          capacity_(std::move(features.capacity)),
          limit_(std::move(features.limit)) {}

    // Long life is stock's charge limit; there is no adaptive charging
    ndk::ScopedAStatus setChargingPolicy(BatteryChargingPolicy policy) override {
        if (!limit_ || (policy != BatteryChargingPolicy::DEFAULT &&
                        policy != BatteryChargingPolicy::LONG_LIFE)) {
            return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
        }
        if (!limit_->setEnabled(policy == BatteryChargingPolicy::LONG_LIFE)) {
            return ndk::ScopedAStatus::fromServiceSpecificError(IHealth::STATUS_UNKNOWN);
        }
        // Applied at once, and the callbacks told
        return update();
    }

    ndk::ScopedAStatus getChargingPolicy(BatteryChargingPolicy* out) override {
        if (!limit_) return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
        *out = limit_->enabled() ? BatteryChargingPolicy::LONG_LIFE
                                 : BatteryChargingPolicy::DEFAULT;
        return ndk::ScopedAStatus::ok();
    }

    // The state of health, from the measured full charge
    ndk::ScopedAStatus getBatteryHealthData(BatteryHealthData* out) override {
        ndk::ScopedAStatus status =
                ::aidl::android::hardware::health::Health::getBatteryHealthData(out);
        if (status.isOk() && capacity_) {
            HealthInfo info;
            if (getHealthInfo(&info).isOk()) {
                out->batteryStateOfHealth =
                        capacity_->stateOfHealth(info.batteryFullChargeDesignCapacityUah);
            }
        }
        return status;
    }

  protected:
    void UpdateHealthInfo(HealthInfo* info) override {
        // The only supply that the kernel calls mains is a charging dock, on
        // the pogo pins
        if (info->chargerAcOnline) {
            info->chargerAcOnline = false;
            info->chargerDockOnline = true;
        }

        // The kernel's power supply is USB whatever the port: report a wall
        // charger as AC, as Android does for its own USB_DCP type
        std::string usb_types;
        if (info->chargerUsbOnline && ::android::base::ReadFileToString(kUsbTypePath, &usb_types) &&
            IsWallCharger(usb_types)) {
            info->chargerUsbOnline = false;
            info->chargerAcOnline = true;
        }

        if (!info->batteryPresent) return;

        // The charger takes none of it, for the user to know why
        if (ChargerOverVoltage()) info->batteryHealth = BatteryHealth::OVER_VOLTAGE;

        const bool plugged = info->chargerAcOnline || info->chargerUsbOnline ||
                             info->chargerWirelessOnline || info->chargerDockOnline;
        // The level in the gauge model's full charge, which the counts take
        const int gauge_level = info->batteryLevel;

        // Done, as the charger says: at a lower float voltage for the
        // battery's age, the gauge doesn't reach 100 %
        if (plugged && ChargerDone()) info->batteryStatus = BatteryStatus::FULL;

        // Held off at the charge limit, the battery runs down slowly, which the
        // kernel calls charging: the counts have to see it fall
        const bool held = limit_ && limit_->held();

        if (cycles_) {
            const bool charging = !held && (info->batteryStatus == BatteryStatus::CHARGING ||
                                            info->batteryStatus == BatteryStatus::FULL);
            info->batteryCycleCount = cycles_->update(gauge_level, charging) + stock_cycles_;
            if (age_) {
                const size_t step = age_->update(info->batteryCycleCount);
                info->batteryLevel = AgeCompensation::scaleLevel(gauge_level, step);
            }
        }

        if (capacity_) {
            capacity_->update(gauge_level, info->batteryCurrentMicroamps,
                              !held && info->batteryStatus == BatteryStatus::CHARGING,
                              info->batteryFullChargeDesignCapacityUah, BoottimeNs());
            if (const int full = capacity_->fullChargeUah(); full > 0) {
                info->batteryFullChargeUah = full;
            }
        }

        info->batteryChargeTimeToFullNowSeconds = chargeTimeSeconds(*info);

        if (limit_) {
            const bool holding = limit_->update(info->batteryLevel, plugged);
            info->chargingPolicy = limit_->enabled() ? BatteryChargingPolicy::LONG_LIFE
                                                     : BatteryChargingPolicy::DEFAULT;
            if (holding) {
                info->chargingState = BatteryChargingState::LONG_LIFE;
                info->batteryStatus = BatteryStatus::NOT_CHARGING;
            }
        }
    }

  private:
    // To the charge limit, if there is one, as stock's
    int64_t chargeTimeSeconds(const HealthInfo& info) {
        if (info.batteryStatus == BatteryStatus::FULL) return 0;
        // The charge left is in the gauge model's full charge
        const int64_t design = info.batteryFullChargeDesignCapacityUah;
        if (info.batteryStatus != BatteryStatus::CHARGING || design <= 0) {
            return HealthInfo::BATTERY_CHARGE_TIME_TO_FULL_NOW_SECONDS_UNSUPPORTED;
        }
        const int level = static_cast<int>(info.batteryChargeCounterUah * int64_t{1000} / design);
        const int target = limit_ && limit_->enabled() ? ChargeLimit::kStopLevel * 10 : 1000;
        return ChargeTimeSeconds(level, target, info.batteryCurrentAverageMicroamps / 1000);
    }

    const std::unique_ptr<CycleCounter> cycles_;
    const int stock_cycles_;
    const std::unique_ptr<AgeCompensation> age_;
    const std::unique_ptr<CapacityEstimator> capacity_;
    const std::unique_ptr<ChargeLimit> limit_;
};

}  // namespace
}  // namespace aidl::android::hardware::health::gts6lwifi

using aidl::android::hardware::health::HalHealthLoop;
using aidl::android::hardware::health::charger::ChargerCallback;
using aidl::android::hardware::health::charger::ChargerModeMain;
using aidl::android::hardware::health::gts6lwifi::AgeCompensation;
using aidl::android::hardware::health::gts6lwifi::BatteryFeatures;
using aidl::android::hardware::health::gts6lwifi::CapacityEstimator;
using aidl::android::hardware::health::gts6lwifi::ChargeLimit;
using aidl::android::hardware::health::gts6lwifi::CycleCounter;
using aidl::android::hardware::health::gts6lwifi::Health;
using aidl::android::hardware::health::gts6lwifi::kCapacityPath;
using aidl::android::hardware::health::gts6lwifi::kChargeBehaviourPath;
using aidl::android::hardware::health::gts6lwifi::kChargeLimitPath;
using aidl::android::hardware::health::gts6lwifi::kChargeVoltagePath;
using aidl::android::hardware::health::gts6lwifi::kCyclesPath;
using aidl::android::hardware::health::gts6lwifi::kStockCyclesPath;
using aidl::android::hardware::health::gts6lwifi::kSuspendedIntervalSeconds;
using aidl::android::hardware::health::gts6lwifi::ReadStockCycles;

int main(int argc, char** argv) {
    // Charger mode (androidboot.mode=charger, plugged in while off) runs
    // without /data, so without what the HAL adds: the charger charges to
    // the battery's own float voltage, with no limit
    const bool charger = argc >= 2 && argv[1] == std::string_view("--charger");

    BatteryFeatures features;
    if (!charger) {
        features.cycles = std::make_unique<CycleCounter>(kCyclesPath);
        features.stock_cycles = ReadStockCycles(kStockCyclesPath);
        features.age = std::make_unique<AgeCompensation>(kChargeVoltagePath);
        features.capacity = std::make_unique<CapacityEstimator>(kCapacityPath);
        features.limit = std::make_unique<ChargeLimit>(kChargeBehaviourPath, kChargeLimitPath);
    }

    auto config = std::make_unique<healthd_config>();
    ::android::hardware::health::InitHealthdConfig(config.get());
    config->periodic_chores_interval_slow = kSuspendedIntervalSeconds;
    auto binder = ndk::SharedRefBase::make<Health>(std::move(config), std::move(features));

    if (charger) return ChargerModeMain(binder, std::make_shared<ChargerCallback>(binder));

    LOG(INFO) << "Starting health HAL.";
    auto hal_health_loop = std::make_shared<HalHealthLoop>(binder, binder);
    return hal_health_loop->StartLoop();
}
