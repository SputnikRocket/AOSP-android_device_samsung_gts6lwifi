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

#include "Finger.h"

namespace gts6lwifi {

using std::chrono::milliseconds;

void Finger::lit() {
    std::lock_guard lock(mMutex);
    mTouch++;
    mTouches = true;
    mLit = true;
    mChanged.notify_all();
}

void Finger::lightIsUsed() {
    std::lock_guard lock(mMutex);
    if (mTouch == mTaken) mLit = false;
}

void Finger::forget() {
    std::lock_guard lock(mMutex);
    if (mTouch != mTaken) return;
    mTouches = false;
    mLit = false;
}

void Finger::lifted() {
    std::lock_guard lock(mMutex);
    mTouches = false;
    mLit = false;
    mChanged.notify_all();
}

bool Finger::isLit() const {
    std::lock_guard lock(mMutex);
    return mLit;
}

void Finger::stop() {
    std::lock_guard lock(mMutex);
    mStopped = true;
    mChanged.notify_all();
}

void Finger::resume() {
    std::lock_guard lock(mMutex);
    mStopped = false;
}

bool Finger::isStopped() const {
    std::lock_guard lock(mMutex);
    return mStopped;
}

template <typename Condition>
Finger::Waited Finger::wait(milliseconds timeout, Condition condition) {
    std::unique_lock lock(mMutex);
    ::android::base::ScopedLockAssertion assumeLocked(mMutex);
    const auto ended = [&]() NO_THREAD_SAFETY_ANALYSIS { return mStopped || condition(); };
    if (timeout == kForever) {
        mChanged.wait(lock, ended);
    } else if (!mChanged.wait_for(lock, timeout, ended)) {
        return Waited::kTimedOut;
    }
    return mStopped ? Waited::kStopped : Waited::kDone;
}

Finger::Waited Finger::waitUntilLit(milliseconds timeout) {
    return wait(timeout, [this]() NO_THREAD_SAFETY_ANALYSIS {
        if (mLit) mTaken = mTouch;
        return mLit;
    });
}

Finger::Waited Finger::waitUntilLifted(milliseconds timeout) {
    return wait(timeout, [this]() NO_THREAD_SAFETY_ANALYSIS { return !mTouches || mTouch != mTaken; });
}

Finger::Waited Finger::sleep(milliseconds time) {
    return wait(time, [] { return false; });
}

}  // namespace gts6lwifi
