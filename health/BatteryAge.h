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

#include <array>
#include <cstddef>
#include <mutex>
#include <optional>
#include <string>

namespace aidl::android::hardware::health::gts6lwifi {

// One of stock's age steps: from this many charge cycles, the battery is
// charged to a lower float voltage, and its full charge is a smaller one
// (the fuel gauge model's maximum charge, in the model's units)
struct AgeStep {
    int cycles;
    int floatMillivolts;
    int maxCharge;
};

// Stock's (battery,age_data and the fuel gauge's battery0,q_max_table in
// Samsung's device tree for the SM-T860)
inline constexpr std::array<AgeStep, 5> kAgeSteps = {{
        {0, 4350, 0x32d0},
        {300, 4330, 0x32c7},
        {400, 4310, 0x31db},
        {700, 4290, 0x30ef},
        {1000, 4240, 0x2ea2},
}};

// Stock's ageing compensation: as the battery's charge cycles add up, the
// charger charges it to a lower float voltage (the charger driver's
// constant_charge_voltage, a cap), which spares it. Stock also rescales the
// fuel gauge's model, so that the lower full charge still reads 100 %; the
// gauge's driver here doesn't write the model, so the level is rescaled
// instead, by the ratio of the steps' full charges.
class AgeCompensation {
  public:
    // |chargeVoltagePath| is the charger's constant_charge_voltage
    explicit AgeCompensation(std::string chargeVoltagePath);

    static size_t stepFor(int cycles);

    // Takes the charge cycles: sets the charger's float voltage for their
    // step when it changes, and returns the step. Thread-safe.
    size_t update(int cycles);

    // The level for |step|, from the gauge's, which counts in its model's
    // full charge
    static int scaleLevel(int level, size_t step);

  private:
    std::mutex lock_;
    const std::string charge_voltage_path_;
    std::optional<size_t> written_;  // the step whose voltage was written
    bool write_failed_ = false;      // logged once
};

// Stock's charge cycles, from before this HAL counted any: Samsung's
// framework keeps the percents the battery has discharged, added up, in a
// file on the EFS partition (FactoryApp/batt_discharge_level), which is
// mounted read-only. 0 if there is none.
int ReadStockCycles(const std::string& path);

}  // namespace aidl::android::hardware::health::gts6lwifi
