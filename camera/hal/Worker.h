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

#include <android-base/thread_annotations.h>

#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <string>
#include <thread>

namespace gts6lwifi {

// A thread that runs tasks one after another, in the order they are posted
class Worker {
  public:
    explicit Worker(std::string name);
    // Runs the tasks that are left first
    ~Worker();

    void post(std::function<void()> task);
    // Waits for all tasks posted before. Not for use in a task.
    void sync();

  private:
    void run(const std::string& name);

    std::mutex mLock;
    std::condition_variable mCondition;
    std::queue<std::function<void()>> mTasks GUARDED_BY(mLock);
    bool mExit GUARDED_BY(mLock) = false;
    std::thread mThread;  // Last: it uses the others
};

}  // namespace gts6lwifi
