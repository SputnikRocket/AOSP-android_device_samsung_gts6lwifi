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
#include <cstdint>
#include <mutex>

#include <android-base/thread_annotations.h>

namespace gts6lwifi {

// What Android says of the finger on the sensor, for the thread that waits for
// it, and whether that is to stop waiting
class Finger {
  public:
    enum class Waited { kDone, kTimedOut, kStopped };
    static constexpr std::chrono::milliseconds kForever = std::chrono::milliseconds::max();

    // It is on the sensor, and the display lights it
    void lit();
    // Android lights a finger once. The touch that waitUntilLit() returned for
    // isn't lit any more; one that came after it still is.
    void lightIsUsed();
    // As if that touch had ended, for when Android won't tell of its end
    void forget();
    void lifted();
    bool isLit() const;

    // Ends all waiting until resume()
    void stop();
    void resume();
    bool isStopped() const;

    Waited waitUntilLit(std::chrono::milliseconds timeout);
    // That touch, or an earlier one
    Waited waitUntilLifted(std::chrono::milliseconds timeout);
    // Times out after the time given
    Waited sleep(std::chrono::milliseconds time);

  private:
    template <typename Condition>
    Waited wait(std::chrono::milliseconds timeout, Condition condition);

    mutable std::mutex mMutex;
    std::condition_variable mChanged;
    uint64_t mTouch GUARDED_BY(mMutex) = 0;  // counts them
    uint64_t mTaken GUARDED_BY(mMutex) = 0;  // the one that was waited for
    bool mTouches GUARDED_BY(mMutex) = false;
    bool mLit GUARDED_BY(mMutex) = false;
    bool mStopped GUARDED_BY(mMutex) = false;
};

}  // namespace gts6lwifi
