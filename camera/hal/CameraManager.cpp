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

#include "CameraManager.h"

#include <android-base/logging.h>

#include <cstring>

namespace gts6lwifi {

std::shared_ptr<libcamera::CameraManager> CameraManager::get() {
    std::unique_lock lock(mLock);
    ::android::base::ScopedLockAssertion assumeLocked(mLock);
    if (std::shared_ptr<libcamera::CameraManager> manager = mManager.lock()) return manager;
    while (mExists) mReleased.wait(lock);

    auto manager = std::make_unique<libcamera::CameraManager>();
    if (const int error = manager->start(); error != 0) {
        LOG(ERROR) << "Cannot start libcamera: " << strerror(-error);
        return nullptr;
    }
    std::shared_ptr<libcamera::CameraManager> shared(
            manager.release(), [this](libcamera::CameraManager* released) { release(released); });
    mManager = shared;
    mExists = true;
    return shared;
}

void CameraManager::release(libcamera::CameraManager* manager) {
    delete manager;
    {
        std::lock_guard lock(mLock);
        mExists = false;
    }
    mReleased.notify_all();
}

}  // namespace gts6lwifi
