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
#include <optional>
#include <utility>
#include <vector>

#include "LocClient.h"
#include "LocProtocol.h"

namespace gts6lwifi::gnss {

// Has the modem gather positions while the tablet sleeps. All is on the
// client's thread.
class LocBatching {
  public:
    struct Callbacks {
        std::function<void(uint32_t positions)> size;
        std::function<void(const std::vector<PositionReport>& reports)> batch;
    };

    // The client has to outlive this
    LocBatching(LocClient* client, Callbacks callbacks)
        : client_(client), callbacks_(std::move(callbacks)) {}

    // These two take effect with Update()
    void SetWanted(std::optional<BatchingConfig> config) { wanted_ = config; }
    void Clear();
    void Flush();

    // Whether to register for the event that leads to OnFull()
    bool wake_when_full() const { return wanted_ && wanted_->wake_when_full; }

    // Tells the modem what changed
    void Update();

    void OnConnected();
    void OnDisconnected() { running_.reset(); }
    void OnFull();

  private:
    void ReserveBatch();
    void Read();
    void OnRead(LocStatus status, const QmiFields& fields);

    LocClient* const client_;
    const Callbacks callbacks_;

    std::optional<BatchingConfig> wanted_;
    // What the modem was last told
    std::optional<BatchingConfig> running_;
    uint32_t size_ = 0;

    // The batch is read in parts. Nothing else is done with it until its end.
    bool reading_ = false;
    std::vector<PositionReport> read_;
    bool flush_again_ = false;
    bool clear_ = false;
};

}  // namespace gts6lwifi::gnss
