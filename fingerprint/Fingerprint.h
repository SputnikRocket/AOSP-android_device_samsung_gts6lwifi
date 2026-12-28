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

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <aidl/android/hardware/biometrics/fingerprint/BnFingerprint.h>
#include <android-base/thread_annotations.h>

#include "Session.h"

namespace gts6lwifi {

class Fingerprint : public fingerprint::BnFingerprint {
  public:
    // Where Android wants a user's fingers
    using Directory = std::function<std::string(int32_t userId)>;

    Fingerprint(std::shared_ptr<Hardware> hardware, Directory directory)
        : mHardware(std::move(hardware)), mDirectory(std::move(directory)) {}

    ndk::ScopedAStatus getSensorProps(std::vector<fingerprint::SensorProps>* out) override;
    ndk::ScopedAStatus createSession(int32_t sensorId, int32_t userId,
                                     const std::shared_ptr<fingerprint::ISessionCallback>& callback,
                                     std::shared_ptr<fingerprint::ISession>* out) override;

  private:
    const std::shared_ptr<Hardware> mHardware;
    const Directory mDirectory;

    std::mutex mMutex;
    std::weak_ptr<Session> mSession GUARDED_BY(mMutex);
};

}  // namespace gts6lwifi
