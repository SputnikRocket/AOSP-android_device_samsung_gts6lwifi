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

#include "LocClient.h"

#include <endian.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>

#include <algorithm>
#include <cinttypes>
#include <utility>

#include <android-base/logging.h>
#include <android-base/stringprintf.h>

namespace gts6lwifi::gnss {

namespace {

using android::base::StringPrintf;
using android::base::unique_fd;

// As long as stock waits for one
constexpr auto kRequestTimeout = std::chrono::seconds(1);

constexpr size_t kMaxPacketSize = 65536;

// These are done with the response. The others get an indication too.
bool HasIndication(LocMessage message) {
    return message != kLocRegisterEvents && message != kLocStart && message != kLocStop;
}

bool SameAddress(const sockaddr_qrtr& a, const sockaddr_qrtr& b) {
    return a.sq_node == b.sq_node && a.sq_port == b.sq_port;
}

}  // namespace

LocClient::~LocClient() {
    if (!thread_.joinable()) return;
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    eventfd_write(wake_.get(), 1);
    thread_.join();
}

bool LocClient::Start(Callbacks callbacks) {
    callbacks_ = std::move(callbacks);
    buffer_.resize(kMaxPacketSize);

    socket_ = unique_fd(socket(AF_QIPCRTR, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
    if (!socket_.ok()) {
        PLOG(ERROR) << "Can't open a QRTR socket";
        return false;
    }
    if (!LookUpService()) return false;

    wake_ = unique_fd(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
    epoll_ = unique_fd(epoll_create1(EPOLL_CLOEXEC));
    // With EPOLLWAKEUP, the tablet can't suspend between a message's arrival
    // and the return of the callbacks that it leads to
    epoll_event event = {.events = EPOLLIN | EPOLLWAKEUP, .data = {.fd = socket_.get()}};
    epoll_event wake_event = {.events = EPOLLIN, .data = {.fd = wake_.get()}};
    if (epoll_ctl(epoll_.get(), EPOLL_CTL_ADD, socket_.get(), &event) != 0 ||
        epoll_ctl(epoll_.get(), EPOLL_CTL_ADD, wake_.get(), &wake_event) != 0) {
        PLOG(ERROR) << "Can't watch the QRTR socket";
        return false;
    }
    thread_ = std::thread(&LocClient::Run, this);
    return true;
}

// Asks QRTR's name service for the location service, and to be told when it
// comes and goes
bool LocClient::LookUpService() {
    socklen_t length = sizeof(name_service_);
    if (getsockname(socket_.get(), reinterpret_cast<sockaddr*>(&name_service_), &length) != 0) {
        PLOG(ERROR) << "Can't find the QRTR node";
        return false;
    }
    name_service_.sq_port = QRTR_PORT_CTRL;

    qrtr_ctrl_pkt packet = {};
    packet.cmd = htole32(QRTR_TYPE_NEW_LOOKUP);
    packet.server.service = htole32(kLocService);
    if (sendto(socket_.get(), &packet, sizeof(packet), 0,
               reinterpret_cast<const sockaddr*>(&name_service_), sizeof(name_service_)) < 0) {
        PLOG(ERROR) << "Can't ask QRTR's name service for the location service";
        return false;
    }
    return true;
}

void LocClient::Post(std::function<void()> task) {
    {
        std::lock_guard lock(mutex_);
        tasks_.push_back(std::move(task));
    }
    eventfd_write(wake_.get(), 1);
}

void LocClient::Request(LocMessage message, std::vector<uint8_t> fields, Done done) {
    if (!connected()) {
        if (done) done(LocStatus::kDisconnected, QmiFields({}));
        return;
    }
    requests_.push_back({.message = message, .fields = std::move(fields), .done = std::move(done)});
}

void LocClient::Run() {
    pthread_setname_np(pthread_self(), "loc_client");
    while (true) {
        epoll_event event;
        const int count = epoll_wait(epoll_.get(), &event, 1, TimeoutMs());
        if (count < 0 && errno != EINTR) PLOG(FATAL) << "Can't wait for messages";

        if (count > 0 && event.data.fd == socket_.get()) {
            Receive();
        } else if (count > 0) {
            eventfd_t value;
            eventfd_read(wake_.get(), &value);
            {
                std::lock_guard lock(mutex_);
                if (stopping_) return;
            }
            RunTasks();
        }
        if (sent_ && Clock::now() >= requests_.front().deadline) {
            FinishRequest(LocStatus::kNoAnswer);
        }
        SendNext();
    }
}

int LocClient::TimeoutMs() const {
    if (!sent_) return -1;
    const auto left =
            std::chrono::ceil<std::chrono::milliseconds>(requests_.front().deadline - Clock::now());
    return std::max<int>(left.count(), 0);
}

void LocClient::RunTasks() {
    std::vector<std::function<void()>> tasks;
    {
        std::lock_guard lock(mutex_);
        tasks.swap(tasks_);
    }
    for (const auto& task : tasks) task();
}

void LocClient::Receive() {
    sockaddr_qrtr from = {};
    socklen_t length = sizeof(from);
    const ssize_t size = recvfrom(socket_.get(), buffer_.data(), buffer_.size(), 0,
                                  reinterpret_cast<sockaddr*>(&from), &length);
    if (size < 0) {
        if (errno != EAGAIN && errno != EINTR) PLOG(ERROR) << "Can't receive from QRTR";
        return;
    }
    const std::span<const uint8_t> packet(buffer_.data(), size);
    if (from.sq_port == QRTR_PORT_CTRL) {
        // Only this node's name service may say where services are
        if (from.sq_node == name_service_.sq_node) HandleControlPacket(packet);
        return;
    }
    if (!service_ || !SameAddress(from, *service_)) return;
    if (std::optional<QmiMessage> message = ParseQmiMessage(packet)) {
        HandleMessage(*message);
    } else {
        LOG(WARNING) << "Malformed message of " << size << " bytes";
    }
}

void LocClient::HandleControlPacket(std::span<const uint8_t> packet) {
    qrtr_ctrl_pkt control;
    if (packet.size() < sizeof(control)) return;
    memcpy(&control, packet.data(), sizeof(control));
    // An empty entry ends the list of the services there already are
    if (le32toh(control.server.service) != kLocService) return;

    const sockaddr_qrtr server = {.sq_family = AF_QIPCRTR,
                                  .sq_node = le32toh(control.server.node),
                                  .sq_port = le32toh(control.server.port)};
    switch (le32toh(control.cmd)) {
        case QRTR_TYPE_NEW_SERVER:
            if (service_ && SameAddress(server, *service_)) return;
            // The modem may be back before its end was noticed
            if (service_) Disconnect();
            LOG(INFO) << StringPrintf("Location service at %" PRIu32 ":%" PRIu32, server.sq_node,
                                      server.sq_port);
            service_ = server;
            callbacks_.connected();
            break;
        case QRTR_TYPE_DEL_SERVER:
            if (!service_ || !SameAddress(server, *service_)) return;
            LOG(WARNING) << "The location service went away";
            Disconnect();
            break;
    }
}

void LocClient::HandleMessage(const QmiMessage& message) {
    const uint16_t id = message.header.message;
    if (message.header.type == QmiType::kResponse) {
        if (!sent_ || message.header.transaction != requests_.front().transaction) return;
        if (std::optional<uint16_t> error = DecodeResponseError(message.fields)) {
            LOG(WARNING) << StringPrintf("Request 0x%04x: QMI error %" PRIu16, id, *error);
            FinishRequest(LocStatus::kRejected);
        } else if (!HasIndication(requests_.front().message)) {
            FinishRequest(LocStatus::kSuccess);
        }
    } else if (message.header.type == QmiType::kIndication) {
        if (sent_ && id == requests_.front().message) {
            FinishRequest(DecodeStatus(message.fields), message.fields);
        } else {
            callbacks_.indication(id, message.fields);
        }
    }
}

void LocClient::SendNext() {
    while (!sent_ && !requests_.empty()) {
        PendingRequest& request = requests_.front();
        request.transaction = ++last_transaction_;
        request.deadline = Clock::now() + kRequestTimeout;
        sent_ = true;
        const std::vector<uint8_t> packet =
                BuildQmiRequest(request.transaction, request.message, request.fields);
        if (sendto(socket_.get(), packet.data(), packet.size(), 0,
                   reinterpret_cast<const sockaddr*>(&*service_), sizeof(*service_)) < 0) {
            PLOG(ERROR) << "Can't send to the location service";
            FinishRequest(LocStatus::kRejected);
        }
    }
}

// Ends the request that was sent
void LocClient::FinishRequest(LocStatus status, const QmiFields& fields) {
    const PendingRequest request = std::move(requests_.front());
    requests_.pop_front();
    sent_ = false;
    if (status != LocStatus::kSuccess) {
        LOG(WARNING) << StringPrintf("Request 0x%04x failed: %s (%" PRIu32 ")", request.message,
                                     ToString(status), static_cast<uint32_t>(status));
    }
    if (request.done) request.done(status, fields);
}

void LocClient::Disconnect() {
    service_.reset();
    sent_ = false;
    for (const PendingRequest& request : std::exchange(requests_, {})) {
        if (request.done) request.done(LocStatus::kDisconnected, QmiFields({}));
    }
    callbacks_.disconnected();
}

}  // namespace gts6lwifi::gnss
