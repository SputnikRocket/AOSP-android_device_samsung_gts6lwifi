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

/*
 * Android's sensor service offers itself to HALs as
 * android.frameworks.sensorservice. It has the accelerometer turned on for as
 * long as someone listens; that doesn't keep the tablet awake.
 */

#define LOG_TAG "AHAL_GravitySensor"

#include "GravitySensor.h"

#include <chrono>
#include <string>

#include <aidl/android/frameworks/sensorservice/BnEventQueueCallback.h>
#include <aidl/android/frameworks/sensorservice/ISensorManager.h>
#include <android-base/logging.h>
#include <android/binder_manager.h>

using aidl::android::frameworks::sensorservice::BnEventQueueCallback;
using aidl::android::frameworks::sensorservice::IEventQueue;
using aidl::android::frameworks::sensorservice::ISensorManager;
using aidl::android::hardware::sensors::Event;
using aidl::android::hardware::sensors::SensorInfo;
using aidl::android::hardware::sensors::SensorType;

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

// Five times a second: a tablet is raised no faster than that matters for, and
// the sound's own blocks wake the processor much more often
constexpr int32_t kPeriodUs = 200'000;
// How long to wait after the service refused, or while it isn't up
constexpr std::chrono::seconds kRetry{10};

}  // namespace

// The service calls it on the HAL's binder threads. One of its own for each time
// the sensor is turned on: a late event of the last time doesn't count.
class GravitySensor::Listener final : public BnEventQueueCallback {
  public:
    ndk::ScopedAStatus onEvent(const Event& event) override {
        if (event.sensorType == SensorType::ACCELEROMETER &&
            event.payload.getTag() == Event::EventPayload::vec3) {
            const auto& vec3 = event.payload.get<Event::EventPayload::vec3>();
            std::lock_guard l(mLock);
            mFilter.add({vec3.x, vec3.y, vec3.z}, event.timestamp);
        }
        return ndk::ScopedAStatus::ok();
    }

    std::optional<Gravity> gravity() {
        std::lock_guard l(mLock);
        return mFilter.get();
    }

  private:
    std::mutex mLock;
    GravityFilter mFilter GUARDED_BY(mLock);
};

void GravitySensor::Reader::setActive(bool active) {
    if (active == mActive) {
        return;
    }
    mActive = active;
    {
        std::lock_guard l(mSensor->mLock);
        mSensor->mReaders += active ? 1 : -1;
        if (active && !mSensor->mThread.joinable()) {
            mSensor->mThread = std::thread(&GravitySensor::run, mSensor.get());
        }
    }
    mSensor->mChanged.notify_one();
}

std::optional<Gravity> GravitySensor::Reader::gravity() const {
    if (!mActive) {
        return std::nullopt;
    }
    std::shared_ptr<Listener> listener;
    {
        std::lock_guard l(mSensor->mLock);
        listener = mSensor->mListener;
    }
    return listener != nullptr ? listener->gravity() : std::nullopt;
}

GravitySensor::~GravitySensor() {
    std::thread thread;
    {
        std::lock_guard l(mLock);
        mStopping = true;
        thread = std::move(mThread);
    }
    mChanged.notify_one();
    if (thread.joinable()) {
        thread.join();
    }
}

// Without the sensor, the sound goes on as if there were no setting for it
std::optional<GravitySensor::Session> GravitySensor::open() {
    const std::string name = std::string(ISensorManager::descriptor) + "/default";
    const auto manager =
            ISensorManager::fromBinder(ndk::SpAIBinder(AServiceManager_checkService(name.c_str())));
    if (manager == nullptr) {
        LOG(WARNING) << __func__ << ": no sensor service";
        return std::nullopt;
    }
    Session session;
    session.listener = ndk::SharedRefBase::make<Listener>();
    SensorInfo info;
    ndk::ScopedAStatus status = manager->getDefaultSensor(SensorType::ACCELEROMETER, &info);
    if (status.isOk()) {
        session.handle = info.sensorHandle;
        status = manager->createEventQueue(session.listener, &session.queue);
    }
    if (status.isOk() && session.queue != nullptr) {
        status = session.queue->enableSensor(session.handle, kPeriodUs,
                                             0 /*maxBatchReportLatencyUs*/);
    }
    if (!status.isOk() || session.queue == nullptr) {
        LOG(WARNING) << __func__ << ": no accelerometer: " << status.getDescription();
        return std::nullopt;
    }
    LOG(DEBUG) << __func__ << ": listening to " << info.name;
    return session;
}

// Fails if the service has restarted meanwhile, which turned it off as well
void GravitySensor::close(const Session& session) {
    const ndk::ScopedAStatus status = session.queue->disableSensor(session.handle);
    LOG(DEBUG) << __func__ << ": " << status.getDescription();
}

void GravitySensor::run() {
    std::optional<Session> session;
    std::unique_lock l(mLock);
    ::android::base::ScopedLockAssertion lock_assertion(mLock);
    while (!mStopping) {
        const bool needed = mReaders > 0;
        if (needed == session.has_value()) {
            mChanged.wait(l);
            continue;
        }
        mListener.reset();
        l.unlock();
        if (needed) {
            session = open();
        } else {
            close(*session);
            session.reset();
        }
        l.lock();
        if (session.has_value()) {
            mListener = session->listener;
        } else if (needed && !mStopping) {
            mChanged.wait_for(l, kRetry);
        }
    }
    l.unlock();
    if (session.has_value()) {
        close(*session);
    }
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
