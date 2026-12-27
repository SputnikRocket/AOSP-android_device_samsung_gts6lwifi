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

#include "LocBatching.h"

#include <algorithm>
#include <utility>

#include <android-base/logging.h>

namespace gts6lwifi::gnss {

namespace {

// As many positions as stock asks for
constexpr uint32_t kBatchSize = 20;

}  // namespace

void LocBatching::Clear() {
    wanted_.reset();
    clear_ = true;
    flush_again_ = false;
}

void LocBatching::Flush() {
    if (reading_) {
        flush_again_ = true;
    } else {
        Read();
    }
}

void LocBatching::Update() {
    if (!client_->connected() || reading_) return;

    if (running_ && running_ != wanted_) {
        client_->Request(kLocStopBatching, EncodeStopBatching());
        running_.reset();
    }
    if (std::exchange(clear_, false)) {
        client_->Request(kLocReleaseBatch, EncodeReleaseBatch());
        ReserveBatch();
    }
    if (wanted_ && !running_) {
        client_->Request(kLocSetOperationMode, EncodeSetStandaloneMode());
        client_->Request(kLocStartBatching, EncodeStartBatching(*wanted_),
                         [this](LocStatus status, const QmiFields&) {
                             // The next change is another chance
                             if (status != LocStatus::kSuccess) running_.reset();
                         });
        running_ = wanted_;
    }
}

void LocBatching::OnConnected() {
    // A new modem's batch is empty
    clear_ = false;
    ReserveBatch();
}

void LocBatching::OnFull() {
    if (wake_when_full() && !reading_) Read();
}

// The modem says how much of it there's room for
void LocBatching::ReserveBatch() {
    client_->Request(kLocGetBatchSize, EncodeGetBatchSize(kBatchSize),
                     [this](LocStatus status, const QmiFields& fields) {
                         if (status == LocStatus::kDisconnected) return;
                         size_ = status == LocStatus::kSuccess ? DecodeGetBatchSize(fields) : 0;
                         LOG(INFO) << "The modem batches up to " << size_ << " positions";
                         callbacks_.size(size_);
                     });
}

void LocBatching::Read() {
    reading_ = true;
    client_->Request(kLocReadBatch, EncodeReadBatch(kMaxBatchRead),
                     [this](LocStatus status, const QmiFields& fields) { OnRead(status, fields); });
}

void LocBatching::OnRead(LocStatus status, const QmiFields& fields) {
    if (status == LocStatus::kSuccess) {
        const std::vector<PositionReport> reports = DecodeReadBatch(fields);
        read_.insert(read_.end(), reports.begin(), reports.end());
        // The modem may go on adding to it meanwhile
        if (!clear_ && reports.size() >= kMaxBatchRead && read_.size() < size_) {
            Read();
            return;
        }
    }
    reading_ = false;
    std::vector<PositionReport> reports = std::exchange(read_, {});
    if (!clear_) {
        std::ranges::stable_sort(reports, {}, &PositionReport::utc_ms);
        callbacks_.batch(reports);
    }
    if (std::exchange(flush_again_, false)) {
        Read();
    } else {
        Update();
    }
}

}  // namespace gts6lwifi::gnss
