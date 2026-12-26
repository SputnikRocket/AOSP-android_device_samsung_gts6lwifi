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

#include <array>
#include <string>
#include <vector>

#include <android-base/unique_fd.h>

namespace gts6lwifi::sensors {

// A grip sensor: an ABOV A96T356 of the kernel's, an IIO device with two
// proximity channels that sends an event when something comes close to one's
// electrode or leaves it.
class GripSensor {
  public:
    static constexpr size_t kChannels = 2;
    using Near = std::array<bool, kChannels>;

    // The kernel's grip sensors, in the order of their labels
    static std::vector<GripSensor> FindAll();

    // Turns the events on, with the state at that time, or off
    bool SetEnabled(bool enabled);
    // Takes the events waiting; true if they changed the state
    bool ReadEvents();
    // Has the sensor take what it measures now as nothing being close
    bool Calibrate();

    // What the device tree calls it: "proximity-grip" or "proximity-wifi"
    const std::string& label() const { return label_; }
    const Near& near() const { return near_; }
    // Readable when events wait
    int event_fd() const { return event_fd_.get(); }

  private:
    GripSensor(std::string path, std::string label, ::android::base::unique_fd event_fd)
        : path_(std::move(path)), label_(std::move(label)), event_fd_(std::move(event_fd)) {}

    bool ReadState();

    std::string path_;  // in sysfs
    std::string label_;
    ::android::base::unique_fd event_fd_;
    Near near_ = {};
};

}  // namespace gts6lwifi::sensors
