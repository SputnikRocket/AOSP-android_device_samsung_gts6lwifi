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

#include <pthread.h>

#include <future>
#include <utility>

namespace gts6lwifi {

Worker::Worker(std::string name) : mThread(&Worker::run, this, std::move(name)) {}

Worker::~Worker() {
    {
        std::lock_guard lock(mLock);
        mExit = true;
    }
    mCondition.notify_one();
    mThread.join();
}

void Worker::post(std::function<void()> task) {
    {
        std::lock_guard lock(mLock);
        mTasks.push(std::move(task));
    }
    mCondition.notify_one();
}

void Worker::sync() {
    std::promise<void> done;
    post([&done] { done.set_value(); });
    done.get_future().wait();
}

void Worker::run(const std::string& name) {
    pthread_setname_np(pthread_self(), name.c_str());

    std::unique_lock lock(mLock);
    ::android::base::ScopedLockAssertion assumeLocked(mLock);
    while (true) {
        while (!mExit && mTasks.empty()) mCondition.wait(lock);
        if (mTasks.empty()) return;

        std::function<void()> task = std::move(mTasks.front());
        mTasks.pop();
        lock.unlock();
        task();
        task = nullptr;
        lock.lock();
    }
}

}  // namespace gts6lwifi
