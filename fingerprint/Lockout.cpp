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

#define LOG_TAG "gts6lwifi-fingerprint-lockout"

#include "Lockout.h"

#include <algorithm>
#include <limits>

#include <android-base/logging.h>

using namespace std::chrono_literals;

namespace gts6lwifi {

namespace {

constexpr uint32_t kFailuresForPause = 5;
constexpr uint32_t kFailuresForPassword = 20;
constexpr auto kPause = 30s;

}  // namespace

Lockout::Lockout(const UserStorage& storage, Now now)
    : mStorage(storage), mNow(now), mFailures(storage.failures()) {
    // How much of a pause is left isn't known after a restart
    startPause();
}

void Lockout::startPause() {
    if (mFailures != 0 && mFailures % kFailuresForPause == 0) mPauseEnds = mNow() + kPause;
}

Lockout::State Lockout::state() const {
    if (mFailures >= kFailuresForPassword) return State::kPermanent;
    return remaining() > 0ms ? State::kTimed : State::kNone;
}

std::chrono::milliseconds Lockout::remaining() const {
    return std::max(std::chrono::ceil<std::chrono::milliseconds>(mPauseEnds - mNow()), 0ms);
}

void Lockout::addFailure() {
    if (mFailures != std::numeric_limits<uint32_t>::max()) mFailures++;
    startPause();
    if (!mStorage.storeFailures(mFailures)) LOG(ERROR) << "a failure may be forgotten";
}

void Lockout::clear() {
    mPauseEnds = {};
    if (mFailures == 0) return;
    mFailures = 0;
    mStorage.storeFailures(0);
}

}  // namespace gts6lwifi
