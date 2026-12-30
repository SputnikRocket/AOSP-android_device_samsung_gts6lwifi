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

#include <gtest/gtest.h>
#include <perfmgr/FlagProvider.h>

namespace android::perfmgr {

// Whether flags can be overridden. In a build whose flags are read-only, as aconfig makes them
// unless the release configuration says otherwise, their getters are constants that don't ask the
// provider.
inline bool CanOverrideFlags() {
    FlagProvider &provider = FlagProvider::GetInstance();
    const bool baseValue = powerhal::flags::test_flag();
    provider.OverrideValue(powerhal::flags::test_flag, !baseValue);
    const bool overridden = powerhal::flags::test_flag() != baseValue;
    provider.DropOverride(powerhal::flags::test_flag);
    return overridden;
}

#define SKIP_IF_FLAGS_ARE_READ_ONLY()                            \
    if (!CanOverrideFlags()) {                                   \
        GTEST_SKIP() << "The flags of this build are read-only"; \
    }

}  // namespace android::perfmgr
