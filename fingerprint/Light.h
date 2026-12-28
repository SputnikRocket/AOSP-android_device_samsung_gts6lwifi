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

#include <mutex>
#include <string>

#include <android-base/thread_annotations.h>

namespace gts6lwifi {

// Lights the finger on the sensor. The display is the light: SystemUI shows a
// spot over the sensor, and dims everything else, for the panel to go up to
// its high brightness mode without a flash of the whole screen.
class Light {
  public:
    virtual ~Light() = default;

    // On returning from turnOn(), the panel shows it
    virtual void turnOn() = 0;
    virtual void turnOff() = 0;
};

// Raises the panel's backlight, which the composer sets otherwise
class BacklightLight : public Light {
  public:
    // directory: of the backlight, in /sys
    explicit BacklightLight(std::string directory) : mDirectory(std::move(directory)) {}
    ~BacklightLight() override { turnOff(); }

    void turnOn() override;
    void turnOff() override;

  private:
    const std::string mDirectory;
    std::mutex mMutex;
    // While the light is on, what they were and are
    std::string mNormal GUARDED_BY(mMutex);
    std::string mMaximum GUARDED_BY(mMutex);
};

}  // namespace gts6lwifi
