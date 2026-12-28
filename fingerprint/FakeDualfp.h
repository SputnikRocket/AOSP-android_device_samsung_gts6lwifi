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
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "Messages.h"
#include "TrustedApp.h"

namespace gts6lwifi::dualfp {

// Stands in for the application, for tests. It asks for the steps that the
// real one is known to ask for, and finds in a "finger" what the test put in.
class FakeDualfp {
  public:
    // What the sensor sees at a touch
    struct Touch {
        uint32_t finger = 0;  // of the user's, or 0 for another one
        uint32_t badImage = 0;
        bool updatesTemplate = false;
    };

    // What the test sets
    std::vector<uint8_t> acceptedCalibration;  // empty for any
    std::deque<Touch> touches;
    uint32_t progressPerTouch = 50;
    size_t templateSize = 1000;
    bool acceptsTokens = true;
    bool restoresTokenKey = true;
    bool isLoaded = true;

    // What it did
    std::vector<Control> controls;
    std::vector<uint32_t> cancelled;
    uint32_t preparedTimes = 0;
    uint32_t tokenKeysSet = 0;
    size_t templatesReceived = 0;
    bool wasLit = false;
    uint32_t enrolledFinger = 0;

    std::unique_ptr<TrustedApp> open();

    // Data as the application pads it: it says its length
    static std::vector<uint8_t> sized(size_t size, uint8_t fill);

  private:
    class App;

    void answer(const uint8_t* command, uint8_t* response);
    void prepare(const PrepareCommand& command, PrepareResponse* response);
    void capture(uint32_t* next, uint32_t* waitMs);
    void control(const ControlCommand& command, ControlResponse* response);

    int mStep = 0;  // of the capture or the finish
    uint32_t mProgress = 0;
    uint64_t mAuthenticatorId = 0;
    uint64_t mChallenge = 0;
};

}  // namespace gts6lwifi::dualfp
