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
// (CycleCounter.h). The kernel reports the rest: the fuel gauge the level,
// voltage, current, temperature and health, the MUIC whether a charger is
// plugged in.

#include <memory>
#include <string_view>
#include <utility>

#include <android-base/logging.h>
#include <health-impl/ChargerUtils.h>
#include <health-impl/Health.h>
#include <health/utils.h>

#include "CycleCounter.h"

namespace aidl::android::hardware::health::gts6lwifi {
namespace {

// Created by init (android.hardware.health-service.gts6lwifi.rc)
constexpr char kCyclesPath[] = "/data/vendor/health/cycles";

class Health : public ::aidl::android::hardware::health::Health {
  public:
    Health(std::unique_ptr<healthd_config> config, std::unique_ptr<CycleCounter> cycles)
        : ::aidl::android::hardware::health::Health("default", std::move(config)),
          cycles_(std::move(cycles)) {}

  protected:
    void UpdateHealthInfo(HealthInfo* info) override {
        if (!cycles_ || !info->batteryPresent) return;

        const bool charging = info->batteryStatus == BatteryStatus::CHARGING ||
                              info->batteryStatus == BatteryStatus::FULL;
        info->batteryCycleCount = cycles_->update(info->batteryLevel, charging);
    }

  private:
    const std::unique_ptr<CycleCounter> cycles_;  // none in charger mode
};

}  // namespace
}  // namespace aidl::android::hardware::health::gts6lwifi

using aidl::android::hardware::health::HalHealthLoop;
using aidl::android::hardware::health::charger::ChargerCallback;
using aidl::android::hardware::health::charger::ChargerModeMain;
using aidl::android::hardware::health::gts6lwifi::CycleCounter;
using aidl::android::hardware::health::gts6lwifi::Health;
using aidl::android::hardware::health::gts6lwifi::kCyclesPath;

int main(int argc, char** argv) {
    // Charger mode (androidboot.mode=charger, plugged in while off) runs
    // without /data, so without the cycle count
    const bool charger = argc >= 2 && argv[1] == std::string_view("--charger");

    auto config = std::make_unique<healthd_config>();
    ::android::hardware::health::InitHealthdConfig(config.get());
    auto binder = ndk::SharedRefBase::make<Health>(
            std::move(config), charger ? nullptr : std::make_unique<CycleCounter>(kCyclesPath));

    if (charger) return ChargerModeMain(binder, std::make_shared<ChargerCallback>(binder));

    LOG(INFO) << "Starting health HAL.";
    auto hal_health_loop = std::make_shared<HalHealthLoop>(binder, binder);
    return hal_health_loop->StartLoop();
}
