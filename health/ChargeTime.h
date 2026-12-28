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

namespace aidl::android::hardware::health::gts6lwifi {

// How long the battery takes to charge, in seconds, from |level| to |target|
// (in tenths of a percent of the fuel gauge's), at the current |chargeMa|
// that it charges with now; -1 if it can't be told. As stock's: at that
// current up to where the charger holds the voltage and the current starts to
// fall, and from there by stock's table. Stock takes the current that the
// charger's type should give; the measured one also tells of a weak
// charger, a warm battery, or what the tablet draws meanwhile.
int ChargeTimeSeconds(int level, int target, int chargeMa);

}  // namespace aidl::android::hardware::health::gts6lwifi
