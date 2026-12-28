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
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "LocBatching.h"
#include "LocClient.h"
#include "LocGeofences.h"
#include "LocProtocol.h"

namespace gts6lwifi::gnss {

// Unless a client asks for more, or for less
constexpr int32_t kDefaultIntervalMs = 1000;

// The shortest interval that stock asks the engine for
constexpr int32_t kMinIntervalMs = 100;

// From one of Android's, where 0 is for no particular one
uint32_t ToIntervalMs(int32_t interval_ms);

struct MeasurementConfig {
    uint32_t interval_ms = kDefaultIntervalMs;
    bool full_tracking = false;
};

/*
 * The modem's GNSS engine: keeps it doing what's asked for here, over the
 * modem's restarts too. Everything can be called from any thread, and returns
 * at once: the work is done on the client's thread, in the order of the calls.
 */
class LocEngine {
  public:
    // Called on the client's thread
    class Listener {
      public:
        virtual ~Listener() = default;
        virtual void OnPosition(const PositionReport& report) = 0;
        // used: those in the last position
        virtual void OnSatellites(const std::vector<SatelliteInfo>& satellites,
                                  const std::vector<SatelliteSignal>& used) = 0;
        virtual void OnNmea(const std::string& sentence) = 0;
        virtual void OnMeasurements(const MeasurementReport& report) = 0;
        // While there are measurements to report
        virtual void OnSatelliteOrbit(const SatelliteOrbit& orbit) = 0;
        // The engine would start faster with these
        virtual void OnTimeRequest() = 0;
        virtual void OnPositionRequest() = 0;
        // Also when the modem refused the file that it was given
        virtual void OnOrbitsRequest() = 0;
        // How many positions a batch can hold: 0 if there's no batching
        virtual void OnBatchSize(uint32_t positions) = 0;
        // The answer to each FlushBatch(), or a batch that's full
        virtual void OnBatch(const std::vector<PositionReport>& reports) = 0;
        virtual void OnGeofenceBreach(int id, const GeofenceBreach& breach) = 0;
        // Whether geofences are watched
        virtual void OnGeofenceAvailability(bool available) = 0;
        // What the engine has used, since long ago, in millijoules: when the
        // modem starts, and as the answer to each ReadEnergy(). Nothing if
        // the modem doesn't tell.
        virtual void OnEnergy(std::optional<double> energy_mj) = 0;
    };

    // The listener has to outlive the engine
    explicit LocEngine(Listener* listener);

    bool Init();

    // The engine is locked, and nothing runs, until it's enabled. Either way,
    // positions, satellites, NMEA and batches are no longer wanted.
    void SetEnabled(bool enabled);

    // Whether others than Android may get positions, over the mobile network.
    // They may not, until it's allowed.
    void SetNetworkAccess(bool allowed);

    // A session runs while there are positions or measurements to report
    void SetPositionConfig(const SessionConfig& config);
    void SetPositionsWanted(bool wanted);
    void SetSatellitesWanted(bool wanted);
    void SetNmeaWanted(bool wanted);
    // Nothing for no measurements
    void SetMeasurements(std::optional<MeasurementConfig> config);

    // In place of the one before
    void SetBlocklist(const SatelliteBlocklist& blocklist);

    // The modem gathers positions by itself, beside any session. Nothing to
    // stop.
    void SetBatching(std::optional<BatchingConfig> config);
    void FlushBatch();
    // Stops it, and drops what the batch holds
    void ClearBatch();

    // The modem watches geofences by itself. last_entered: whether the client
    // knows the tablet to be inside it, if it knows. The results come on the
    // client's thread.
    using Done = LocGeofences::Done;
    void AddGeofence(int id, const GeofenceConfig& config, GeofenceBreaches wanted,
                     std::optional<bool> last_entered, Done done);
    void PauseGeofence(int id, Done done);
    void ResumeGeofence(int id, GeofenceBreaches wanted, Done done);
    void RemoveGeofence(int id, Done done);
    void RemoveAllGeofences();

    // Without the modem, the answer comes once it's there
    void ReadEnergy();

    // utc_ms was the time at elapsed_ms, on the clock that counts since boot
    void InjectTime(int64_t utc_ms, int64_t elapsed_ms, uint32_t uncertainty_ms);
    void InjectPosition(double latitude, double longitude, float accuracy_m);
    // Predicted orbits (XTRA)
    void InjectOrbits(std::vector<uint8_t> file);
    void DeleteAllAssistance();
    // Of AssistanceData
    void DeleteAssistance(uint32_t data);

  private:
    struct OrbitTransfer {
        std::vector<uint8_t> file;
        LocMessage message;
        size_t part_size;
        uint16_t parts;
        uint16_t part = 1;  // the one being sent
    };

    void OnConnected();
    void OnDisconnected();
    void OnIndication(uint16_t message, const QmiFields& fields);
    LocLock WantedLock() const;
    std::optional<SessionConfig> WantedSession() const;
    uint64_t WantedEvents() const;
    void Update();
    void StartSession(const SessionConfig& config);
    void EnableSecondBand();
    void RequestEnergy();
    void StartOrbitTransfer(std::vector<uint8_t> file);
    void SendOrbitPart();
    void OnOrbitPartDone(LocStatus status);
    void RequestOtherOrbits();

    Listener* const listener_;

    // All below are the client's thread's own. What's wanted:
    bool enabled_ = false;
    bool network_access_ = false;
    SessionConfig position_config_;
    bool positions_wanted_ = false;
    bool satellites_wanted_ = false;
    bool nmea_wanted_ = false;
    std::optional<MeasurementConfig> measurement_config_;
    SatelliteBlocklist blocklist_;

    // What the modem was last told
    std::optional<SessionConfig> session_;
    std::optional<uint64_t> events_;
    std::optional<LocLock> lock_;
    // It refused a session with a mode or an interval of its own
    bool plain_sessions_only_ = false;

    std::vector<SatelliteSignal> signals_used_;
    MeasurementAssembler assembler_;
    OrbitLimits orbit_limits_;
    std::unique_ptr<OrbitTransfer> orbits_;
    // Sent after the one that's underway
    std::vector<uint8_t> next_orbits_;
    // How often another file was asked for since the modem last did
    int orbit_retries_ = 0;

    LocBatching batching_;
    LocGeofences geofences_;

    // Last, for its thread to stop before the rest goes
    LocClient client_;
};

}  // namespace gts6lwifi::gnss
