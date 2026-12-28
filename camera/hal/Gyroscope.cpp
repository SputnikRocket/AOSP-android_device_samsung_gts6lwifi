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

#define LOG_TAG "CameraHal"

#include "Gyroscope.h"

#include <aidl/android/frameworks/sensorservice/BnEventQueueCallback.h>
#include <aidl/android/frameworks/sensorservice/ISensorManager.h>
#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <time.h>

#include <string>

namespace gts6lwifi {

using ::aidl::android::frameworks::sensorservice::BnEventQueueCallback;
using ::aidl::android::frameworks::sensorservice::ISensorManager;
using ::aidl::android::hardware::sensors::Event;
using ::aidl::android::hardware::sensors::SensorInfo;
using ::aidl::android::hardware::sensors::SensorType;
using ::ndk::ScopedAStatus;

namespace {

// 200 Hz, the most without a permission: several samples for each frame, and
// for each swing of a shaking hand
constexpr int32_t kSamplingPeriodUs = 5000;

int64_t now(clockid_t clock) {
    timespec time = {};
    clock_gettime(clock, &time);
    return time.tv_sec * 1'000'000'000LL + time.tv_nsec;
}

}  // namespace

class Gyroscope::Listener : public BnEventQueueCallback {
  public:
    Listener(bool front, int32_t orientation) : mFront(front), mOrientation(orientation) {}

    ScopedAStatus onEvent(const Event& event) override {
        if (event.sensorType != SensorType::GYROSCOPE ||
            event.payload.getTag() != Event::EventPayload::Tag::vec3) {
            return ScopedAStatus::ok();
        }
        const auto& rate = event.payload.get<Event::EventPayload::Tag::vec3>();
        // Android's sensors count the time asleep, too, but frames don't
        const int64_t asleepNs = now(CLOCK_BOOTTIME) - now(CLOCK_MONOTONIC);
        std::lock_guard lock(mLock);
        mMotion.add(event.timestamp - asleepNs,
                    toImageAxes({rate.x, rate.y, rate.z}, mFront, mOrientation));
        return ScopedAStatus::ok();
    }

    Motion motion() const {
        std::lock_guard lock(mLock);
        return mMotion;
    }

    void clear() {
        std::lock_guard lock(mLock);
        mMotion = {};
    }

  private:
    const bool mFront;
    const int32_t mOrientation;
    mutable std::mutex mLock;
    Motion mMotion GUARDED_BY(mLock);
};

Gyroscope::Gyroscope(bool front, int32_t orientation)
    : mListener(ndk::SharedRefBase::make<Listener>(front, orientation)) {}

Gyroscope::~Gyroscope() {
    stop();
}

void Gyroscope::start() {
    if (mStarted) return;
    mStarted = true;
    mListener->clear();
    mWorker.post([this] { enable(); });
}

void Gyroscope::stop() {
    if (!mStarted) return;
    mStarted = false;
    mWorker.post([this] { disable(); });
}

Motion Gyroscope::motion() const {
    return mListener->motion();
}

void Gyroscope::enable() {
    if (!mQueue) {
        const std::string name = std::string(ISensorManager::descriptor) + "/default";
        const std::shared_ptr<ISensorManager> manager = ISensorManager::fromBinder(
                ndk::SpAIBinder(AServiceManager_checkService(name.c_str())));
        SensorInfo sensor;
        if (!manager || !manager->getDefaultSensor(SensorType::GYROSCOPE, &sensor).isOk() ||
            !manager->createEventQueue(mListener, &mQueue).isOk() || !mQueue) {
            LOG(ERROR) << "Cannot use the gyroscope: videos will not be stabilised";
            mQueue.reset();
            return;
        }
        mSensor = sensor.sensorHandle;
    }
    if (const ScopedAStatus status = mQueue->enableSensor(mSensor, kSamplingPeriodUs, 0);
        !status.isOk()) {
        LOG(ERROR) << "Cannot start the gyroscope: " << status.getDescription();
        // The sensor service may be another one the next time
        mQueue.reset();
    }
}

void Gyroscope::disable() {
    if (!mQueue) return;
    if (const ScopedAStatus status = mQueue->disableSensor(mSensor); !status.isOk()) {
        LOG(ERROR) << "Cannot stop the gyroscope: " << status.getDescription();
        mQueue.reset();
    }
}

}  // namespace gts6lwifi
