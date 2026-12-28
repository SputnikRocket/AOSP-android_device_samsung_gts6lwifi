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

#include "Storage.h"

namespace gts6lwifi {

// How often a wrong finger may be tried, as Android's compatibility definition
// wants it: after 5 a pause of 30 seconds, and after 20 the password. The
// count is the user's, and outlives restarts.
class Lockout {
  public:
    enum class State { kNone, kTimed, kPermanent };
    using Clock = std::chrono::steady_clock;
    using Now = Clock::time_point (*)();

    explicit Lockout(const UserStorage& storage, Now now = &Clock::now);

    State state() const;
    // Of a timed one
    std::chrono::milliseconds remaining() const;

    void addFailure();
    void clear();

  private:
    void startPause();

    const UserStorage mStorage;
    const Now mNow;
    uint32_t mFailures;
    Clock::time_point mPauseEnds;
};

}  // namespace gts6lwifi
