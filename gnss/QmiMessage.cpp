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

#include "QmiMessage.h"

namespace gts6lwifi::gnss {

namespace {

constexpr size_t kFieldHeaderSize = 3;

}  // namespace

std::optional<QmiReader> QmiFields::Find(uint8_t type) const {
    std::span<const uint8_t> left = fields_;
    while (left.size() >= kFieldHeaderSize) {
        uint16_t length;
        memcpy(&length, &left[1], sizeof(length));
        if (left.size() - kFieldHeaderSize < length) break;
        if (left[0] == type) return QmiReader(left.subspan(kFieldHeaderSize, length));
        left = left.subspan(kFieldHeaderSize + length);
    }
    return std::nullopt;
}

std::optional<QmiMessage> ParseQmiMessage(std::span<const uint8_t> packet) {
    QmiHeader header;
    if (packet.size() < sizeof(header)) return std::nullopt;
    memcpy(&header, packet.data(), sizeof(header));
    std::span<const uint8_t> fields = packet.subspan(sizeof(header));
    if (fields.size() < header.length) return std::nullopt;
    return QmiMessage{header, QmiFields(fields.first(header.length))};
}

std::vector<uint8_t> BuildQmiRequest(uint16_t transaction, uint16_t message,
                                     std::span<const uint8_t> fields) {
    return QmiWriter()
            .Write(QmiType::kRequest, transaction, message, static_cast<uint16_t>(fields.size()))
            .WriteBytes(fields)
            .data();
}

}  // namespace gts6lwifi::gnss
