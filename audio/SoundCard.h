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

namespace aidl::android::hardware::audio::core::gts6lwifi {

// The sound card's periods, for the speakers and the microphones: 20 ms at
// 48 kHz. AudioFlinger mixes, and reads, a period at a time
// (PrimaryModule.cpp), so the ADSP's interrupt at the end of each wakes the
// stream once, 50 times a second. Two of them: one plays, or records, while
// Android fills, or reads, the other.
inline constexpr unsigned int kPeriodFrames = 960;
inline constexpr unsigned int kPeriodCount = 2;

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
