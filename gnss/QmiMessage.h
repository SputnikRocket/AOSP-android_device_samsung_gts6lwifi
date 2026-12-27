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

/*
 * Qualcomm's QMI messages, as they go over QRTR: a header (its type, a
 * transaction ID, the message's ID and the length of the rest), then the
 * fields as TLVs (an 8-bit type, a 16-bit length, the value). Everything is
 * packed and little-endian.
 */

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace gts6lwifi::gnss {

static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);

enum class QmiType : uint8_t {
    kRequest = 0,
    kResponse = 2,
    kIndication = 4,
};

struct QmiHeader {
    QmiType type;
    uint16_t transaction;
    uint16_t message;
    uint16_t length;
} __attribute__((packed));

// Reads packed values one after the other. Reading past the end fails, and
// so does every read after that.
class QmiReader {
  public:
    explicit QmiReader(std::span<const uint8_t> data) : data_(data) {}

    template <typename T>
    bool Read(T* value) {
        static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>);
        if (!ok_ || data_.size() < sizeof(T)) return ok_ = false;
        memcpy(value, data_.data(), sizeof(T));
        data_ = data_.subspan(sizeof(T));
        return true;
    }

    template <typename T, typename... Rest>
    bool Read(T* value, Rest*... rest) {
        return Read(value) && Read(rest...);
    }

    std::string_view RemainingText() const {
        return {reinterpret_cast<const char*>(data_.data()), data_.size()};
    }

  private:
    std::span<const uint8_t> data_;
    bool ok_ = true;
};

// The fields of a message that was received
class QmiFields {
  public:
    explicit QmiFields(std::span<const uint8_t> fields) : fields_(fields) {}

    // The field's value, if the message has it
    std::optional<QmiReader> Find(uint8_t type) const;

    // Reads a field made of these values. False if the message lacks it, or
    // if it's too short.
    template <typename... T>
    bool Get(uint8_t type, T*... values) const {
        std::optional<QmiReader> reader = Find(type);
        return reader && reader->Read(values...);
    }

    template <typename T>
    std::optional<T> Get(uint8_t type) const {
        T value;
        if (!Get(type, &value)) return std::nullopt;
        return value;
    }

  private:
    std::span<const uint8_t> fields_;
};

// Writes packed values one after the other
class QmiWriter {
  public:
    template <typename... T>
    QmiWriter& Write(T... values) {
        static_assert(((std::is_arithmetic_v<T> || std::is_enum_v<T>) && ...));
        (WriteBytes({reinterpret_cast<const uint8_t*>(&values), sizeof(values)}), ...);
        return *this;
    }

    QmiWriter& WriteBytes(std::span<const uint8_t> bytes) {
        data_.insert(data_.end(), bytes.begin(), bytes.end());
        return *this;
    }

    const std::vector<uint8_t>& data() const { return data_; }

  private:
    std::vector<uint8_t> data_;
};

// The fields of a message to send
class QmiFieldsWriter {
  public:
    // Adds a field made of these values
    template <typename... T>
    QmiFieldsWriter& Put(uint8_t type, T... values) {
        return Put(type, QmiWriter().Write(values...));
    }

    QmiFieldsWriter& Put(uint8_t type, const QmiWriter& value) {
        writer_.Write(type, static_cast<uint16_t>(value.data().size())).WriteBytes(value.data());
        return *this;
    }

    const std::vector<uint8_t>& data() const { return writer_.data(); }

  private:
    QmiWriter writer_;
};

// A message that was received
struct QmiMessage {
    QmiHeader header;
    QmiFields fields;
};

// Nothing if it's malformed
std::optional<QmiMessage> ParseQmiMessage(std::span<const uint8_t> packet);

std::vector<uint8_t> BuildQmiRequest(uint16_t transaction, uint16_t message,
                                     std::span<const uint8_t> fields);

}  // namespace gts6lwifi::gnss
