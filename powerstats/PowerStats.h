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

#pragma once

#include <vector>

#include <aidl/android/hardware/power/stats/BnPowerStats.h>

#include "PowerEntities.h"

namespace gts6lwifi::powerstats {

// How long the tablet's parts were in their power states. The tablet has
// nothing that measures the energy of its supplies, so there are no energy
// meters and no energy consumers.
class PowerStats : public aidl::android::hardware::power::stats::BnPowerStats {
  public:
    // An entity's place in the list is its ID, and so is a state's
    explicit PowerStats(std::vector<Entity> entities);

    ndk::ScopedAStatus getPowerEntityInfo(
            std::vector<aidl::android::hardware::power::stats::PowerEntity>* _aidl_return) override;
    ndk::ScopedAStatus getStateResidency(
            const std::vector<int32_t>& powerEntityIds,
            std::vector<aidl::android::hardware::power::stats::StateResidencyResult>* _aidl_return)
            override;

    ndk::ScopedAStatus getEnergyConsumerInfo(
            std::vector<aidl::android::hardware::power::stats::EnergyConsumer>* _aidl_return)
            override;
    ndk::ScopedAStatus getEnergyConsumed(
            const std::vector<int32_t>& energyConsumerIds,
            std::vector<aidl::android::hardware::power::stats::EnergyConsumerResult>* _aidl_return)
            override;
    ndk::ScopedAStatus getEnergyMeterInfo(
            std::vector<aidl::android::hardware::power::stats::Channel>* _aidl_return) override;
    ndk::ScopedAStatus readEnergyMeter(
            const std::vector<int32_t>& channelIds,
            std::vector<aidl::android::hardware::power::stats::EnergyMeasurement>* _aidl_return)
            override;

  private:
    const std::vector<Entity> mEntities;
};

}  // namespace gts6lwifi::powerstats
