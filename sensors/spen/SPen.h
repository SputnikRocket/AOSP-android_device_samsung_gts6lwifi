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

#include <string>

#include <android-base/unique_fd.h>

namespace gts6lwifi::sensors {

// The S Pen on the tablet's back, by the digitizer: its input device has a
// switch for the pen, and the kernel a power supply for the pen's battery.
class SPen {
  public:
    SPen();

    // Whether the kernel has the digitizer
    bool ok() const { return switch_fd_.ok(); }

    // Whether the pen is on the tablet's back
    bool attached() const { return attached_; }
    // Whether the pen is on or over the screen
    bool IsNearScreen() const;
    // Takes the switch's events waiting; true if they changed attached()
    bool ReadEvents();
    // Readable when events wait
    int event_fd() const { return switch_fd_.get(); }

    // These return 0 or an errno. The digitizer is asked, or told: they may
    // take half a second.
    static int GetCharging(bool* charging);
    static int SetChargingAllowed(bool allowed);
    static int SetWakeupAllowed(bool allowed);

  private:
    bool ReadState();

    ::android::base::unique_fd switch_fd_;
    bool attached_ = false;
};

}  // namespace gts6lwifi::sensors
