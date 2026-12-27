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

#include <linux/qrtr.h>

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include <android-base/thread_annotations.h>
#include <android-base/unique_fd.h>

#include "LocProtocol.h"

namespace gts6lwifi::gnss {

/*
 * A client of the modem's location service, with a thread of its own that
 * does all of its work: it finds the service, again whenever the modem
 * restarts, sends the requests one at a time, each once the one before it is
 * done (as stock does), and hands out what the service sends.
 */
class LocClient {
  public:
    // All are called on the client's thread
    struct Callbacks {
        std::function<void()> connected;
        std::function<void()> disconnected;
        std::function<void(uint16_t message, const QmiFields& fields)> indication;
    };
    // fields: the indication's, if the request got as far as one
    using Done = std::function<void(LocStatus status, const QmiFields& fields)>;

    ~LocClient();

    // False if this kernel or this process can't use QRTR
    bool Start(Callbacks callbacks);

    // Runs a task on the client's thread, after those posted before it
    void Post(std::function<void()> task) EXCLUDES(mutex_);

    // Sends a request after those before it are done. Only on the client's
    // thread, and only while connected. A failure is logged. Requests still
    // waiting when the service goes away are dropped, and their callbacks
    // told so.
    void Request(LocMessage message, std::vector<uint8_t> fields, Done done = nullptr);

    bool connected() const { return service_.has_value(); }

  private:
    using Clock = std::chrono::steady_clock;

    struct PendingRequest {
        LocMessage message;
        std::vector<uint8_t> fields;
        Done done;
        // Once it's sent
        uint16_t transaction = 0;
        Clock::time_point deadline;
    };

    bool LookUpService();
    void Run();
    int TimeoutMs() const;
    void RunTasks() EXCLUDES(mutex_);
    void Receive();
    void HandleControlPacket(std::span<const uint8_t> packet);
    void HandleMessage(const QmiMessage& message);
    void SendNext();
    void FinishRequest(LocStatus status, const QmiFields& fields = QmiFields({}));
    void Disconnect();

    Callbacks callbacks_;
    android::base::unique_fd socket_;
    android::base::unique_fd wake_;
    android::base::unique_fd epoll_;
    std::thread thread_;

    std::mutex mutex_;
    std::vector<std::function<void()>> tasks_ GUARDED_BY(mutex_);
    bool stopping_ GUARDED_BY(mutex_) = false;

    // The thread's own
    sockaddr_qrtr name_service_ = {};
    std::optional<sockaddr_qrtr> service_;
    std::deque<PendingRequest> requests_;
    bool sent_ = false;  // the first request was
    uint16_t last_transaction_ = 0;
    std::vector<uint8_t> buffer_;
};

}  // namespace gts6lwifi::gnss
