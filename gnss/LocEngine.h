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

#include "LocClient.h"
#include "LocProtocol.h"

namespace gts6lwifi::gnss {

// The engine reports no more often than this
constexpr int32_t kMinIntervalMs = 1000;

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
                                  const std::vector<Satellite>& used) = 0;
        virtual void OnNmea(const std::string& sentence) = 0;
        virtual void OnMeasurements(const MeasurementReport& report) = 0;
        // The engine would start faster with these
        virtual void OnTimeRequest() = 0;
        virtual void OnPositionRequest() = 0;
        virtual void OnOrbitsRequest() = 0;
    };

    // The listener has to outlive the engine
    explicit LocEngine(Listener* listener) : listener_(listener) {}

    bool Init();

    // The engine is locked, and nothing runs, until it's enabled. Either way,
    // positions, satellites and NMEA are no longer wanted.
    void SetEnabled(bool enabled);

    // A session runs while there are positions or measurements to report
    void SetPositionConfig(const SessionConfig& config);
    void SetPositionsWanted(bool wanted);
    void SetSatellitesWanted(bool wanted);
    void SetNmeaWanted(bool wanted);
    // Nothing for no measurements
    void SetMeasurementInterval(std::optional<uint32_t> interval_ms);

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
    std::optional<SessionConfig> WantedSession() const;
    uint64_t WantedEvents() const;
    void Update();
    void StartOrbitTransfer(std::vector<uint8_t> file);
    void SendOrbitPart();
    void OnOrbitPartDone(LocStatus status);

    Listener* const listener_;

    // All below are the client's thread's own. What's wanted:
    bool enabled_ = false;
    SessionConfig position_config_;
    bool positions_wanted_ = false;
    bool satellites_wanted_ = false;
    bool nmea_wanted_ = false;
    std::optional<uint32_t> measurement_interval_ms_;

    // What the modem was last told
    std::optional<SessionConfig> session_;
    std::optional<uint64_t> events_;
    std::optional<LocLock> lock_;

    std::vector<Satellite> satellites_used_;
    MeasurementAssembler assembler_;
    OrbitLimits orbit_limits_;
    std::unique_ptr<OrbitTransfer> orbits_;
    // Sent after the one that's underway
    std::vector<uint8_t> next_orbits_;

    // Last, for its thread to stop before the rest goes
    LocClient client_;
};

}  // namespace gts6lwifi::gnss
