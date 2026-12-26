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
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "LocClient.h"
#include "LocProtocol.h"

namespace gts6lwifi::gnss {

// Has the modem watch geofences while the tablet sleeps, and gives them back
// to it after it restarted. All is on the client's thread.
class LocGeofences {
  public:
    using Done = std::function<void(LocStatus status)>;
    using OnBreachCallback = std::function<void(int id, const GeofenceBreach& breach)>;

    // The client has to outlive this
    LocGeofences(LocClient* client, OnBreachCallback on_breach)
        : client_(client), on_breach_(std::move(on_breach)) {}

    // last_entered: whether the tablet is known to be inside
    void Add(int id, const GeofenceConfig& config, GeofenceBreaches wanted,
             std::optional<bool> last_entered, const Done& done);
    void Pause(int id, const Done& done);
    void Resume(int id, GeofenceBreaches wanted, const Done& done);
    void Remove(int id, const Done& done);
    void RemoveAll();

    bool empty() const { return geofences_.empty(); }

    void OnConnected();
    void OnDisconnected();
    void OnBreach(const GeofenceBreach& breach);

  private:
    struct Geofence {
        GeofenceConfig config;
        GeofenceBreaches wanted;
        std::optional<bool> last_entered;
        bool paused = false;
        // Tells it from others that had the same ID
        uint32_t serial = 0;
        // Once the modem has it
        std::optional<uint32_t> modem_id;
    };

    void SetPaused(Geofence* geofence, bool paused, const Done& done);
    void SendAdd(int id, const Geofence& geofence, const Done& done);
    void OnAdded(int id, uint32_t serial, uint32_t modem_id);
    void SendEdit(LocMessage message, std::vector<uint8_t> fields, const Done& done);

    LocClient* const client_;
    const OnBreachCallback on_breach_;
    std::map<int, Geofence> geofences_;  // by the client's IDs
    uint32_t last_serial_ = 0;
};

}  // namespace gts6lwifi::gnss
