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

#include "Worker.h"

namespace gts6lwifi {

Worker::Worker() : mThread([this] { run(); }) {}

Worker::~Worker() {
    {
        std::lock_guard lock(mMutex);
        mExit = true;
    }
    mChanged.notify_all();
    mThread.join();
}

void Worker::post(Task task, Clock::time_point when) {
    {
        std::lock_guard lock(mMutex);
        mTasks.emplace(when, std::move(task));
    }
    mChanged.notify_all();
}

void Worker::run() {
    std::unique_lock lock(mMutex);
    ::android::base::ScopedLockAssertion assumeLocked(mMutex);
    while (!mExit) {
        if (mTasks.empty()) {
            mChanged.wait(lock);
        } else if (const auto when = mTasks.begin()->first; when > Clock::now()) {
            mChanged.wait_until(lock, when);
        } else {
            const Task task = std::move(mTasks.extract(mTasks.begin()).mapped());
            lock.unlock();
            task();
            lock.lock();
        }
    }
}

}  // namespace gts6lwifi
