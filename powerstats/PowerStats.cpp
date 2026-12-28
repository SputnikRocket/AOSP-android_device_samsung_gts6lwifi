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

#include "PowerStats.h"

#include <numeric>
#include <utility>

namespace gts6lwifi::powerstats {

using ::aidl::android::hardware::power::stats::Channel;
using ::aidl::android::hardware::power::stats::EnergyConsumer;
using ::aidl::android::hardware::power::stats::EnergyConsumerResult;
using ::aidl::android::hardware::power::stats::EnergyMeasurement;
using ::aidl::android::hardware::power::stats::PowerEntity;
using ::aidl::android::hardware::power::stats::StateResidencyResult;
using ::ndk::ScopedAStatus;

namespace {

// For the lists that are empty here, where every ID is a wrong one
template <typename T>
ScopedAStatus none(const std::vector<int32_t>& ids, std::vector<T>* results) {
    results->clear();
    return ids.empty() ? ScopedAStatus::ok()
                       : ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
}

}  // namespace

PowerStats::PowerStats(std::vector<Entity> entities) : mEntities(std::move(entities)) {}

ScopedAStatus PowerStats::getPowerEntityInfo(std::vector<PowerEntity>* _aidl_return) {
    _aidl_return->clear();
    for (const auto& entity : mEntities) {
        PowerEntity& info = _aidl_return->emplace_back();
        info.id = static_cast<int32_t>(_aidl_return->size()) - 1;
        info.name = entity.name;
        for (const auto& state : entity.states) {
            const auto id = static_cast<int32_t>(info.states.size());
            info.states.push_back({.id = id, .name = state.name});
        }
    }
    return ScopedAStatus::ok();
}

ScopedAStatus PowerStats::getStateResidency(const std::vector<int32_t>& powerEntityIds,
                                            std::vector<StateResidencyResult>* _aidl_return) {
    _aidl_return->clear();

    std::vector<int32_t> ids = powerEntityIds;
    if (ids.empty()) {
        ids.resize(mEntities.size());
        std::iota(ids.begin(), ids.end(), 0);
    }

    for (const int32_t id : ids) {
        if (id < 0 || static_cast<size_t>(id) >= mEntities.size()) {
            _aidl_return->clear();
            return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }

        StateResidencyResult& result = _aidl_return->emplace_back();
        result.id = id;
        for (const auto& state : mEntities[id].states) {
            const auto stateId = static_cast<int32_t>(result.stateResidencyData.size());
            const Residency residency = readResidency(state);
            result.stateResidencyData.push_back({
                    .id = stateId,
                    .totalTimeInStateMs = residency.timeMs,
                    .totalStateEntryCount = residency.entryCount,
                    .lastEntryTimestampMs = residency.lastEntryMs,
            });
        }
    }
    return ScopedAStatus::ok();
}

ScopedAStatus PowerStats::getEnergyConsumerInfo(std::vector<EnergyConsumer>* _aidl_return) {
    return none({}, _aidl_return);
}

ScopedAStatus PowerStats::getEnergyConsumed(const std::vector<int32_t>& energyConsumerIds,
                                            std::vector<EnergyConsumerResult>* _aidl_return) {
    return none(energyConsumerIds, _aidl_return);
}

ScopedAStatus PowerStats::getEnergyMeterInfo(std::vector<Channel>* _aidl_return) {
    return none({}, _aidl_return);
}

ScopedAStatus PowerStats::readEnergyMeter(const std::vector<int32_t>& channelIds,
                                          std::vector<EnergyMeasurement>* _aidl_return) {
    return none(channelIds, _aidl_return);
}

}  // namespace gts6lwifi::powerstats
