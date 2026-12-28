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
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

#include <android-base/thread_annotations.h>

namespace gts6lwifi {

// A thread that does one task after the other
class Worker {
  public:
    using Clock = std::chrono::steady_clock;
    using Task = std::function<void()>;

    Worker();
    // Finishes the task it is at, and drops the others
    ~Worker();

    // At that time, or as soon as the tasks before it are done
    void post(Task task, Clock::time_point when = Clock::now());

  private:
    void run();

    std::mutex mMutex;
    std::condition_variable mChanged;
    std::multimap<Clock::time_point, Task> mTasks GUARDED_BY(mMutex);
    bool mExit GUARDED_BY(mMutex) = false;
    std::thread mThread;  // last, as it uses the others
};

}  // namespace gts6lwifi
