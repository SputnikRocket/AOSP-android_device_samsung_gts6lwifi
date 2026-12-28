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

#include "LocEngine.h"

#include <algorithm>
#include <span>
#include <utility>

#include <android-base/logging.h>

#include "Clocks.h"

namespace gts6lwifi::gnss {

namespace {

// What one message can hold
constexpr size_t kMaxOrbitPartSize = 1024;

// The framework goes on to its next server with each download: this goes
// around all three of them once
constexpr int kMaxOrbitRetries = 2;

// Whether it's the file that the modem doesn't want
bool IsBadFile(LocStatus status) {
    return status == LocStatus::kInvalidParameter || status == LocStatus::kXtraVersionCheckFailed;
}

// One that every version of the engine takes
SessionConfig ToPlain(SessionConfig config) {
    config.power = PowerMode::kNormal;
    config.interval_ms = std::max<uint32_t>(config.interval_ms, kDefaultIntervalMs);
    return config;
}

}  // namespace

uint32_t ToIntervalMs(int32_t interval_ms) {
    return interval_ms == 0 ? kDefaultIntervalMs : std::max(interval_ms, kMinIntervalMs);
}

LocEngine::LocEngine(Listener* listener)
    : listener_(listener),
      batching_(&client_,
                {.size = [listener](uint32_t positions) { listener->OnBatchSize(positions); },
                 .batch =
                         [listener](const std::vector<PositionReport>& reports) {
                             listener->OnBatch(reports);
                         }}),
      geofences_(&client_, [listener](int id, const GeofenceBreach& breach) {
          listener->OnGeofenceBreach(id, breach);
      }) {}

bool LocEngine::Init() {
    return client_.Start({
            .connected = [this] { OnConnected(); },
            .disconnected = [this] { OnDisconnected(); },
            .indication = [this](uint16_t message,
                                 const QmiFields& fields) { OnIndication(message, fields); },
    });
}

void LocEngine::SetEnabled(bool enabled) {
    client_.Post([this, enabled] {
        enabled_ = enabled;
        positions_wanted_ = false;
        satellites_wanted_ = false;
        nmea_wanted_ = false;
        batching_.SetWanted(std::nullopt);
        Update();
    });
}

void LocEngine::SetNetworkAccess(bool allowed) {
    client_.Post([this, allowed] {
        network_access_ = allowed;
        Update();
    });
}

void LocEngine::SetPositionConfig(const SessionConfig& config) {
    client_.Post([this, config] {
        position_config_ = config;
        Update();
    });
}

void LocEngine::SetPositionsWanted(bool wanted) {
    client_.Post([this, wanted] {
        positions_wanted_ = wanted;
        Update();
    });
}

void LocEngine::SetSatellitesWanted(bool wanted) {
    client_.Post([this, wanted] {
        satellites_wanted_ = wanted;
        Update();
    });
}

void LocEngine::SetNmeaWanted(bool wanted) {
    client_.Post([this, wanted] {
        nmea_wanted_ = wanted;
        Update();
    });
}

void LocEngine::SetMeasurements(std::optional<MeasurementConfig> config) {
    client_.Post([this, config] {
        measurement_config_ = config;
        Update();
    });
}

void LocEngine::SetBlocklist(const SatelliteBlocklist& blocklist) {
    client_.Post([this, blocklist] {
        if (blocklist == blocklist_) return;
        blocklist_ = blocklist;
        if (client_.connected()) client_.Request(kLocSetBlocklist, EncodeSetBlocklist(blocklist_));
    });
}

void LocEngine::SetBatching(std::optional<BatchingConfig> config) {
    client_.Post([this, config] {
        batching_.SetWanted(config);
        Update();
    });
}

void LocEngine::FlushBatch() {
    client_.Post([this] { batching_.Flush(); });
}

void LocEngine::ClearBatch() {
    client_.Post([this] {
        batching_.Clear();
        Update();
    });
}

void LocEngine::AddGeofence(int id, const GeofenceConfig& config, GeofenceBreaches wanted,
                            std::optional<bool> last_entered, Done done) {
    client_.Post([=, this, done = std::move(done)] {
        geofences_.Add(id, config, wanted, last_entered, done);
        Update();
    });
}

void LocEngine::PauseGeofence(int id, Done done) {
    client_.Post([=, this, done = std::move(done)] { geofences_.Pause(id, done); });
}

void LocEngine::ResumeGeofence(int id, GeofenceBreaches wanted, Done done) {
    client_.Post([=, this, done = std::move(done)] { geofences_.Resume(id, wanted, done); });
}

void LocEngine::RemoveGeofence(int id, Done done) {
    client_.Post([=, this, done = std::move(done)] {
        geofences_.Remove(id, done);
        Update();
    });
}

void LocEngine::RemoveAllGeofences() {
    client_.Post([this] {
        geofences_.RemoveAll();
        Update();
    });
}

void LocEngine::ReadEnergy() {
    client_.Post([this] {
        if (client_.connected()) RequestEnergy();
    });
}

void LocEngine::InjectTime(int64_t utc_ms, int64_t elapsed_ms, uint32_t uncertainty_ms) {
    client_.Post([=, this] {
        client_.Request(
                kLocInjectTime,
                EncodeInjectTime(utc_ms + ElapsedNs() / 1000000 - elapsed_ms, uncertainty_ms));
    });
}

void LocEngine::InjectPosition(double latitude, double longitude, float accuracy_m) {
    client_.Post([=, this] {
        client_.Request(kLocInjectPosition, EncodeInjectPosition(latitude, longitude, accuracy_m));
    });
}

void LocEngine::InjectOrbits(std::vector<uint8_t> file) {
    client_.Post([this, file = std::move(file)]() mutable {
        if (orbits_) {
            next_orbits_ = std::move(file);
        } else {
            StartOrbitTransfer(std::move(file));
        }
    });
}

void LocEngine::DeleteAllAssistance() {
    client_.Post([this] { client_.Request(kLocDeleteAssistance, EncodeDeleteAllAssistance()); });
}

void LocEngine::DeleteAssistance(uint32_t data) {
    client_.Post(
            [this, data] { client_.Request(kLocDeleteAssistance, EncodeDeleteAssistance(data)); });
}

void LocEngine::OnConnected() {
    // Registering for events comes first, as in stock
    Update();
    client_.Request(kLocSetNmeaTypes, EncodeSetNmeaTypes());
    client_.Request(kLocSetMeasurementSystems, EncodeSetMeasurementSystems());
    EnableSecondBand();
    RequestEnergy();
    // Even if it's empty: the engine may have kept one
    client_.Request(kLocSetBlocklist, EncodeSetBlocklist(blocklist_));
    batching_.OnConnected();
    geofences_.OnConnected();
}

void LocEngine::OnDisconnected() {
    session_.reset();
    events_.reset();
    lock_.reset();
    plain_sessions_only_ = false;
    assembler_ = {};
    batching_.OnDisconnected();
    geofences_.OnDisconnected();
}

void LocEngine::OnIndication(uint16_t message, const QmiFields& fields) {
    switch (message) {
        case kLocPositionReport: {
            const PositionReport report = DecodePositionReport(fields);
            if (!report.success) return;
            signals_used_ = report.signals_used;
            if (positions_wanted_) listener_->OnPosition(report);
            break;
        }
        case kLocSatelliteReport:
            listener_->OnSatellites(DecodeSatelliteReport(fields), signals_used_);
            break;
        case kLocNmea:
            listener_->OnNmea(DecodeNmea(fields));
            break;
        case kLocMeasurementReport:
            if (auto report = assembler_.Add(fields)) {
                report->full_tracking = session_ && session_->power == PowerMode::kFullTracking;
                listener_->OnMeasurements(*report);
            }
            break;
        case kLocSatelliteOrbit:
            if (auto orbit = DecodeSatelliteOrbit(fields)) listener_->OnSatelliteOrbit(*orbit);
            break;
        case kLocTimeRequest:
            listener_->OnTimeRequest();
            break;
        case kLocPositionRequest:
            listener_->OnPositionRequest();
            break;
        case kLocOrbitsRequest:
            if (auto limits = DecodeOrbitsRequest(fields)) orbit_limits_ = *limits;
            orbit_retries_ = 0;
            listener_->OnOrbitsRequest();
            break;
        case kLocBatchFull:
            batching_.OnFull();
            break;
        case kLocGeofenceBreach:
            if (auto breach = DecodeGeofenceBreach(fields)) geofences_.OnBreach(*breach);
            break;
        case kLocGeofenceAlert:
            if (auto available = DecodeGeofenceAlert(fields)) {
                listener_->OnGeofenceAvailability(*available);
            }
            break;
    }
}

LocLock LocEngine::WantedLock() const {
    if (!enabled_) return LocLock::kAll;
    return network_access_ ? LocLock::kNone : LocLock::kNetwork;
}

std::optional<SessionConfig> LocEngine::WantedSession() const {
    if (!enabled_) return std::nullopt;
    if (!measurement_config_) {
        if (!positions_wanted_) return std::nullopt;
        return plain_sessions_only_ ? ToPlain(position_config_) : position_config_;
    }
    SessionConfig config = {.interval_ms = measurement_config_->interval_ms,
                            .power = measurement_config_->full_tracking ? PowerMode::kFullTracking
                                                                        : PowerMode::kNormal};
    if (positions_wanted_) {
        config.interval_ms = std::min(config.interval_ms, position_config_.interval_ms);
    }
    return plain_sessions_only_ ? ToPlain(config) : config;
}

uint64_t LocEngine::WantedEvents() const {
    // Breaches always, for none to get lost between a geofence and its event
    uint64_t events =
            kEventTimeRequest | kEventOrbitsRequest | kEventPositionRequest | kEventGeofenceBreach;
    if (batching_.wake_when_full()) events |= kEventBatchFull;
    if (!geofences_.empty()) events |= kEventGeofenceAlert;
    if (!WantedSession()) return events;
    // Which satellites are in use comes with the positions
    if (positions_wanted_ || satellites_wanted_) events |= kEventPosition;
    if (satellites_wanted_) events |= kEventSatellites;
    if (nmea_wanted_) events |= kEventNmea;
    if (measurement_config_) events |= kEventMeasurements | kEventSatelliteOrbits;
    return events;
}

// Tells the modem what changed
void LocEngine::Update() {
    if (!client_.connected()) return;

    const std::optional<SessionConfig> session = WantedSession();
    if (session_ && !session) {
        client_.Request(kLocStop, EncodeStop());
        session_.reset();
    }

    const uint64_t events = WantedEvents();
    if (events != events_) {
        client_.Request(kLocRegisterEvents, EncodeRegisterEvents(events));
        events_ = events;
    }

    const LocLock lock = WantedLock();
    if (lock != lock_) {
        client_.Request(kLocSetEngineLock, EncodeSetEngineLock(lock));
        lock_ = lock;
    }

    if (session && session != session_) {
        if (!session_) {
            signals_used_.clear();
            assembler_ = {};
        }
        // Starting the session that's running changes its configuration
        StartSession(*session);
    }

    batching_.Update();
}

void LocEngine::StartSession(const SessionConfig& config) {
    client_.Request(kLocSetOperationMode, EncodeSetStandaloneMode());
    client_.Request(kLocStart, EncodeStart(config), [=, this](LocStatus status, const QmiFields&) {
        // Unless another has been asked for since
        if (status == LocStatus::kSuccess || session_ != config) return;
        // The next change is another chance
        session_.reset();
        if (status != LocStatus::kRejected) return;
        // If that's not even for a plain one, it's not about the mode
        plain_sessions_only_ = config != ToPlain(config);
        if (!plain_sessions_only_) return;
        LOG(WARNING) << "Trying a session without a power mode or a short interval";
        Update();
    });
    session_ = config;
}

// The modem keeps this setting, so it's only written if it has to be
void LocEngine::EnableSecondBand() {
    client_.Request(kLocGetSecondBand, {}, [this](LocStatus status, const QmiFields& fields) {
        if (status != LocStatus::kSuccess || DecodeGetSecondBand(fields).value_or(true)) return;
        LOG(INFO) << "Turning on the second band";
        client_.Request(kLocSetSecondBand, EncodeEnableSecondBand());
    });
}

void LocEngine::RequestEnergy() {
    client_.Request(kLocGetEnergy, {}, [this](LocStatus status, const QmiFields& fields) {
        // It's asked again when the modem is back
        if (status == LocStatus::kDisconnected) return;
        listener_->OnEnergy(status == LocStatus::kSuccess ? DecodeGetEnergy(fields) : std::nullopt);
    });
}

void LocEngine::StartOrbitTransfer(std::vector<uint8_t> file) {
    if (orbit_limits_.max_file_size != 0 && file.size() > orbit_limits_.max_file_size) {
        LOG(ERROR) << "The modem takes " << orbit_limits_.max_file_size
                   << " bytes of orbit data at most, not " << file.size();
        RequestOtherOrbits();
        return;
    }
    size_t part_size = kMaxOrbitPartSize;
    if (orbit_limits_.max_part_size != 0) {
        part_size = std::min<size_t>(part_size, orbit_limits_.max_part_size);
    }
    const size_t parts = (file.size() + part_size - 1) / part_size;
    if (parts == 0 || parts > UINT16_MAX) {
        LOG(ERROR) << "Can't send " << file.size() << " bytes of orbit data";
        return;
    }
    orbits_ = std::make_unique<OrbitTransfer>(OrbitTransfer{.file = std::move(file),
                                                            .message = kLocInjectOrbits,
                                                            .part_size = part_size,
                                                            .parts = static_cast<uint16_t>(parts)});
    SendOrbitPart();
}

void LocEngine::SendOrbitPart() {
    const size_t offset = (orbits_->part - 1) * orbits_->part_size;
    const size_t size = std::min(orbits_->part_size, orbits_->file.size() - offset);
    client_.Request(
            orbits_->message,
            EncodeInjectOrbitsPart(orbits_->message, orbits_->file.size(), orbits_->parts,
                                   orbits_->part, std::span(orbits_->file).subspan(offset, size)),
            [this](LocStatus status, const QmiFields&) { OnOrbitPartDone(status); });
}

void LocEngine::OnOrbitPartDone(LocStatus status) {
    if (status == LocStatus::kSuccess && orbits_->part < orbits_->parts) {
        orbits_->part++;
        SendOrbitPart();
        return;
    }
    if (orbits_->message == kLocInjectOrbits && orbits_->part == 1 &&
        (status == LocStatus::kUnsupported || status == LocStatus::kRejected)) {
        // Later modems have a message of its own for XTRA data
        orbits_->message = kLocInjectXtra;
        SendOrbitPart();
        return;
    }
    if (status == LocStatus::kSuccess) {
        LOG(INFO) << "The modem has new orbit data, " << orbits_->file.size() << " bytes";
        orbit_retries_ = 0;
    } else {
        LOG(ERROR) << "The modem didn't take part " << orbits_->part << " of " << orbits_->parts
                   << " of the orbit data, " << orbits_->file.size()
                   << " bytes: " << ToString(status);
    }
    orbits_.reset();
    if (!next_orbits_.empty()) {
        StartOrbitTransfer(std::exchange(next_orbits_, {}));
    } else if (IsBadFile(status)) {
        RequestOtherOrbits();
    }
}

// Another server may have a file that the modem takes
void LocEngine::RequestOtherOrbits() {
    if (orbit_retries_ >= kMaxOrbitRetries) return;
    orbit_retries_++;
    listener_->OnOrbitsRequest();
}

}  // namespace gts6lwifi::gnss
