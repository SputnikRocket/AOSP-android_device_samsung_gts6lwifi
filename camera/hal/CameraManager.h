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
#include <libcamera/camera_manager.h>

#include <condition_variable>
#include <memory>
#include <mutex>

namespace gts6lwifi {

/*
 * libcamera's camera manager, which a process can only have one of. It only
 * exists while somebody uses it: it keeps the cameras' devices open, and with
 * them the rear camera's lens powered.
 */
class CameraManager {
  public:
    // Starts it if need be. Returns nullptr if it fails.
    std::shared_ptr<libcamera::CameraManager> get();

  private:
    void release(libcamera::CameraManager* manager);

    std::mutex mLock;
    std::condition_variable mReleased;
    std::weak_ptr<libcamera::CameraManager> mManager GUARDED_BY(mLock);
    // Until its destruction is over, which begins with the last reference
    bool mExists GUARDED_BY(mLock) = false;
};

}  // namespace gts6lwifi
