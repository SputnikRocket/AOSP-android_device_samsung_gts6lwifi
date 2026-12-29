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

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include <aidl/android/frameworks/sensorservice/IEventQueue.h>
#include <android-base/thread_annotations.h>

#include "ScreenPitch.h"

namespace aidl::android::hardware::audio::core::gts6lwifi {

// How the tablet is held, by its accelerometer: from Android's sensor service,
// as an app gets it, and only while an output has a use for it. A thread of its
// own does the calls to the service, so that the outputs' never wait for it.
class GravitySensor {
  public:
    // One output's share, used on its worker thread
    class Reader {
      public:
        explicit Reader(std::shared_ptr<GravitySensor> sensor) : mSensor(std::move(sensor)) {}
        ~Reader() { setActive(false); }
        Reader(const Reader&) = delete;
        Reader& operator=(const Reader&) = delete;

        // Whether the output needs it, from now on
        void setActive(bool active);
        // None when not active, and at first
        std::optional<Gravity> gravity() const;

      private:
        const std::shared_ptr<GravitySensor> mSensor;
        bool mActive = false;
    };

    GravitySensor() = default;
    ~GravitySensor();

  private:
    class Listener;
    // The sensor, turned on
    struct Session {
        std::shared_ptr<Listener> listener;
        std::shared_ptr<::aidl::android::frameworks::sensorservice::IEventQueue> queue;
        int32_t handle = 0;
    };

    static std::optional<Session> open();
    static void close(const Session& session);
    void run();

    std::mutex mLock;
    std::condition_variable mChanged;  // mReaders or mStopping
    int mReaders GUARDED_BY(mLock) = 0;
    bool mStopping GUARDED_BY(mLock) = false;
    std::shared_ptr<Listener> mListener GUARDED_BY(mLock);
    std::thread mThread GUARDED_BY(mLock);  // from the first reader on
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
