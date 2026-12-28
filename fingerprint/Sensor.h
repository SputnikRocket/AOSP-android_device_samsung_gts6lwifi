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

#include <memory>
#include <string>

#include <android-base/unique_fd.h>

namespace gts6lwifi {

// The sensor's supply and reset line, which are all that Linux has of it: only
// the secure world talks to it. The application says when to use them.
class Sensor {
  public:
    virtual ~Sensor() = default;

    virtual bool powerOn() = 0;
    virtual void powerOff() = 0;
    virtual bool reset() = 0;
};

// By the GPIO chip that the kernel makes of the sensor's two lines
class GpioSensor : public Sensor {
  public:
    // Returns nullptr if there is no such chip
    static std::unique_ptr<Sensor> open();
    ~GpioSensor() override;

    bool powerOn() override;
    void powerOff() override;
    bool reset() override;

  private:
    explicit GpioSensor(::android::base::unique_fd lines) : mLines(std::move(lines)) {}
    bool set(bool power, bool reset);

    const ::android::base::unique_fd mLines;
};

}  // namespace gts6lwifi
