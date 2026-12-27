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

#define LOG_TAG "gnss-gts6lwifi"

#include "LocGeofences.h"

#include <algorithm>
#include <utility>

#include <android-base/logging.h>

namespace gts6lwifi::gnss {

void LocGeofences::Add(int id, const GeofenceConfig& config, GeofenceBreaches wanted,
                       std::optional<bool> last_entered, const Done& done) {
    const auto [entry, added] = geofences_.try_emplace(id, Geofence{.config = config,
                                                                    .wanted = wanted,
                                                                    .last_entered = last_entered,
                                                                    .serial = ++last_serial_});
    if (!added) {
        done(LocStatus::kGeofenceExists);
        return;
    }
    SendAdd(id, entry->second, [=, this, serial = last_serial_](LocStatus status) {
        if (status != LocStatus::kSuccess) {
            const auto failed = geofences_.find(id);
            if (failed != geofences_.end() && failed->second.serial == serial) {
                geofences_.erase(failed);
            }
        }
        done(status);
    });
}

void LocGeofences::Pause(int id, const Done& done) {
    const auto entry = geofences_.find(id);
    if (entry == geofences_.end()) {
        done(LocStatus::kUnknownGeofence);
        return;
    }
    SetPaused(&entry->second, true, done);
}

void LocGeofences::Resume(int id, GeofenceBreaches wanted, const Done& done) {
    const auto entry = geofences_.find(id);
    if (entry == geofences_.end()) {
        done(LocStatus::kUnknownGeofence);
        return;
    }
    entry->second.wanted = wanted;
    SetPaused(&entry->second, false, done);
}

void LocGeofences::Remove(int id, const Done& done) {
    const auto entry = geofences_.extract(id);
    if (entry.empty()) {
        done(LocStatus::kUnknownGeofence);
    } else if (const auto modem_id = entry.mapped().modem_id) {
        SendEdit(kLocDeleteGeofence, EncodeDeleteGeofence(*modem_id), done);
    } else {
        // Once it's added, or never
        done(LocStatus::kSuccess);
    }
}

void LocGeofences::RemoveAll() {
    for (const auto& [id, geofence] : std::exchange(geofences_, {})) {
        if (geofence.modem_id) {
            client_->Request(kLocDeleteGeofence, EncodeDeleteGeofence(*geofence.modem_id));
        }
    }
}

void LocGeofences::OnConnected() {
    for (const auto& [id, geofence] : geofences_) {
        SendAdd(id, geofence, [id](LocStatus status) {
            if (status != LocStatus::kSuccess) {
                LOG(ERROR) << "Geofence " << id << " is lost until the modem's next restart";
            }
        });
    }
}

void LocGeofences::OnDisconnected() {
    for (auto& [id, geofence] : geofences_) geofence.modem_id.reset();
}

void LocGeofences::OnBreach(const GeofenceBreach& breach) {
    const auto entry = std::ranges::find_if(geofences_, [&breach](const auto& candidate) {
        return candidate.second.modem_id == breach.modem_id;
    });
    if (entry == geofences_.end()) return;
    Geofence& geofence = entry->second;
    // The modem starts from not knowing where the tablet is, and may tell what
    // the client knows. To know it here, it's asked for both kinds of breach.
    if (geofence.paused || geofence.last_entered == breach.entered) return;
    geofence.last_entered = breach.entered;
    if (breach.entered ? geofence.wanted.entering : geofence.wanted.leaving) {
        on_breach_(entry->first, breach);
    }
}

void LocGeofences::SetPaused(Geofence* geofence, bool paused, const Done& done) {
    geofence->paused = paused;
    if (geofence->modem_id) {
        SendEdit(kLocEditGeofence, EncodePauseGeofence(*geofence->modem_id, paused), done);
    } else {
        // Once it's added
        done(LocStatus::kSuccess);
    }
}

void LocGeofences::SendAdd(int id, const Geofence& geofence, const Done& done) {
    client_->Request(
            kLocAddGeofence, EncodeAddGeofence(geofence.config),
            [=, this, serial = geofence.serial](LocStatus status, const QmiFields& fields) {
                const std::optional<uint32_t> modem_id = DecodeAddGeofence(fields);
                if (status == LocStatus::kSuccess && !modem_id) {
                    status = LocStatus::kGeneralFailure;
                }
                if (status == LocStatus::kSuccess) OnAdded(id, serial, *modem_id);
                done(status);
            });
}

// It may have been removed or paused since it was sent
void LocGeofences::OnAdded(int id, uint32_t serial, uint32_t modem_id) {
    const auto entry = geofences_.find(id);
    if (entry == geofences_.end() || entry->second.serial != serial) {
        client_->Request(kLocDeleteGeofence, EncodeDeleteGeofence(modem_id));
        return;
    }
    entry->second.modem_id = modem_id;
    if (entry->second.paused) {
        client_->Request(kLocEditGeofence, EncodePauseGeofence(modem_id, true));
    }
}

void LocGeofences::SendEdit(LocMessage message, std::vector<uint8_t> fields, const Done& done) {
    client_->Request(message, std::move(fields), [done](LocStatus status, const QmiFields&) {
        // A new modem gets the geofence as it is now
        done(status == LocStatus::kDisconnected ? LocStatus::kSuccess : status);
    });
}

}  // namespace gts6lwifi::gnss
