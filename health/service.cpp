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
// reads the power supplies, with the battery's charge cycles counted here
// (CycleCounter.h), and stock's charge limit as Android's long life charging
// policy (ChargeLimit.h). The kernel reports the rest: the fuel gauge the
// level, voltage, current, temperature and health, the MUIC whether a
// charger is plugged in, and which kind.

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <health-impl/ChargerUtils.h>
#include <health-impl/Health.h>
#include <health/utils.h>

#include "ChargeLimit.h"
#include "CycleCounter.h"

namespace aidl::android::hardware::health::gts6lwifi {
namespace {

// Created by init (android.hardware.health-service.gts6lwifi.rc)
constexpr char kCyclesPath[] = "/data/vendor/health/cycles";
constexpr char kChargeLimitPath[] = "/data/vendor/health/charge_limit";

// The charger driver's, which holds the charging off for the limit
constexpr char kChargeBehaviourPath[] = "/sys/class/power_supply/sm5705-charger/charge_behaviour";

// The MUIC's port detection (BC1.2): the type in brackets, e.g.
// "Unknown SDP [DCP] CDP"
constexpr char kUsbTypePath[] = "/sys/class/power_supply/sm5705-usb/usb_type";

// The port types of a wall charger rather than a computer's port
bool IsWallCharger(const std::string& usb_types) {
    const size_t begin = usb_types.find('[');
    const size_t end = usb_types.find(']', begin);
    if (begin == std::string::npos || end == std::string::npos) return false;

    const std::string_view type = std::string_view(usb_types).substr(begin + 1, end - begin - 1);
    return type == "DCP" || type == "ACA" || type == "C" || type == "PD" || type == "PD_PPS";
}

class Health : public ::aidl::android::hardware::health::Health {
  public:
    Health(std::unique_ptr<healthd_config> config, std::unique_ptr<CycleCounter> cycles,
           std::unique_ptr<ChargeLimit> limit)
        : ::aidl::android::hardware::health::Health("default", std::move(config)),
          cycles_(std::move(cycles)),
          limit_(std::move(limit)) {}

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
        *out = limit_->enabled() ? BatteryChargingPolicy::LONG_LIFE : BatteryChargingPolicy::DEFAULT;
        return ndk::ScopedAStatus::ok();
    }

  protected:
    void UpdateHealthInfo(HealthInfo* info) override {
        // The kernel's power supply is USB whatever the port: report a wall
        // charger as AC, as Android does for its own USB_DCP type
        std::string usb_types;
        if (info->chargerUsbOnline && ::android::base::ReadFileToString(kUsbTypePath, &usb_types) &&
            IsWallCharger(usb_types)) {
            info->chargerUsbOnline = false;
            info->chargerAcOnline = true;
        }

        if (!info->batteryPresent) return;

        if (cycles_) {
            const bool charging = info->batteryStatus == BatteryStatus::CHARGING ||
                                  info->batteryStatus == BatteryStatus::FULL;
            info->batteryCycleCount = cycles_->update(info->batteryLevel, charging);
        }

        if (limit_) {
            const bool plugged = info->chargerAcOnline || info->chargerUsbOnline ||
                                 info->chargerWirelessOnline || info->chargerDockOnline;
            const bool held = limit_->update(info->batteryLevel, plugged);
            info->chargingPolicy = limit_->enabled() ? BatteryChargingPolicy::LONG_LIFE
                                                     : BatteryChargingPolicy::DEFAULT;
            if (held) info->chargingState = BatteryChargingState::LONG_LIFE;
        }
    }

  private:
    // None in charger mode, without /data
    const std::unique_ptr<CycleCounter> cycles_;
    const std::unique_ptr<ChargeLimit> limit_;
};

}  // namespace
}  // namespace aidl::android::hardware::health::gts6lwifi

using aidl::android::hardware::health::HalHealthLoop;
using aidl::android::hardware::health::charger::ChargerCallback;
using aidl::android::hardware::health::charger::ChargerModeMain;
using aidl::android::hardware::health::gts6lwifi::ChargeLimit;
using aidl::android::hardware::health::gts6lwifi::CycleCounter;
using aidl::android::hardware::health::gts6lwifi::Health;
using aidl::android::hardware::health::gts6lwifi::kChargeBehaviourPath;
using aidl::android::hardware::health::gts6lwifi::kChargeLimitPath;
using aidl::android::hardware::health::gts6lwifi::kCyclesPath;

int main(int argc, char** argv) {
    // Charger mode (androidboot.mode=charger, plugged in while off) runs
    // without /data, so without the cycle count or the charge limit
    const bool charger = argc >= 2 && argv[1] == std::string_view("--charger");

    auto config = std::make_unique<healthd_config>();
    ::android::hardware::health::InitHealthdConfig(config.get());
    auto binder = ndk::SharedRefBase::make<Health>(
            std::move(config), charger ? nullptr : std::make_unique<CycleCounter>(kCyclesPath),
            charger ? nullptr
                    : std::make_unique<ChargeLimit>(kChargeBehaviourPath, kChargeLimitPath));

    if (charger) return ChargerModeMain(binder, std::make_shared<ChargerCallback>(binder));

    LOG(INFO) << "Starting health HAL.";
    auto hal_health_loop = std::make_shared<HalHealthLoop>(binder, binder);
    return hal_health_loop->StartLoop();
}
