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

#include <chrono>
#include <cstdint>

#include <android-base/chrono_utils.h>

namespace gts6lwifi::gnss {

// Since boot, including suspend: Android's elapsedRealtime()
inline int64_t ElapsedNs() {
    return std::chrono::nanoseconds(android::base::boot_clock::now().time_since_epoch()).count();
}

// The system's idea of UTC
inline int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
            .count();
}

}  // namespace gts6lwifi::gnss
