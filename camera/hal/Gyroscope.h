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

#include <aidl/android/frameworks/sensorservice/IEventQueue.h>
#include <android-base/thread_annotations.h>

#include <cstdint>
#include <memory>
#include <mutex>

#include "Stabilizer.h"
#include "Worker.h"

namespace gts6lwifi {

// The tablet's gyroscope, from Android's sensor service, as a camera's motion
class Gyroscope {
  public:
    // For a camera with this ANDROID_SENSOR_ORIENTATION, on the tablet's front
    // or back
    Gyroscope(bool front, int32_t orientation);
    ~Gyroscope();

    // Don't wait for the sensor service. Its answers can take a while.
    void start();
    void stop();

    // Since the start, in the time of CLOCK_MONOTONIC
    Motion motion() const;

  private:
    class Listener;

    // On the worker
    void enable();
    void disable();

    const std::shared_ptr<Listener> mListener;
    bool mStarted = false;
    // For the worker
    std::shared_ptr<::aidl::android::frameworks::sensorservice::IEventQueue> mQueue;
    int32_t mSensor = 0;

    Worker mWorker{"CameraGyroscope"};  // Last: its tasks use the others
};

}  // namespace gts6lwifi
