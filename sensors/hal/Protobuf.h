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
 * The little of Protocol Buffers' wire format the sensor core's messages
 * need: they are small, and only a few fields of each are read, so they are
 * written and read field by field rather than from generated code.
 */

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace gts6lwifi::sensors {

enum class WireType : uint8_t {
    kVarint = 0,
    kFixed64 = 1,
    kLength = 2,
    kFixed32 = 5,
};

class ProtoWriter {
  public:
    ProtoWriter& Varint(uint32_t field, uint64_t value) {
        Tag(field, WireType::kVarint);
        RawVarint(value);
        return *this;
    }

    ProtoWriter& Bool(uint32_t field, bool value) { return Varint(field, value ? 1 : 0); }

    ProtoWriter& Fixed32(uint32_t field, uint32_t value) {
        Tag(field, WireType::kFixed32);
        RawLittleEndian(value, sizeof(value));
        return *this;
    }

    ProtoWriter& Fixed64(uint32_t field, uint64_t value) {
        Tag(field, WireType::kFixed64);
        RawLittleEndian(value, sizeof(value));
        return *this;
    }

    ProtoWriter& Float(uint32_t field, float value) {
        uint32_t bits;
        memcpy(&bits, &value, sizeof(bits));
        return Fixed32(field, bits);
    }

    // A string, bytes or an embedded message
    ProtoWriter& Bytes(uint32_t field, std::string_view value) {
        Tag(field, WireType::kLength);
        RawVarint(value.size());
        buf_.append(value);
        return *this;
    }

    const std::string& data() const { return buf_; }

  private:
    void Tag(uint32_t field, WireType type) {
        RawVarint((uint64_t{field} << 3) | static_cast<uint8_t>(type));
    }

    void RawVarint(uint64_t value) {
        while (value >= 0x80) {
            buf_.push_back(static_cast<char>((value & 0x7f) | 0x80));
            value >>= 7;
        }
        buf_.push_back(static_cast<char>(value));
    }

    void RawLittleEndian(uint64_t value, size_t size) {
        for (size_t i = 0; i < size; i++) buf_.push_back(static_cast<char>(value >> (8 * i)));
    }

    std::string buf_;
};

struct ProtoField {
    uint32_t number = 0;
    WireType type = WireType::kVarint;
    uint64_t value = 0;      // kVarint, kFixed32 and kFixed64
    std::string_view bytes;  // kLength

    float AsFloat() const {
        float f;
        uint32_t bits = static_cast<uint32_t>(value);
        memcpy(&f, &bits, sizeof(f));
        return f;
    }

    // An integer, however it was sent: the sensor core's attributes are
    // sfixed64, enums are varints
    int64_t AsInt() const {
        if (type == WireType::kFixed32) return static_cast<int32_t>(value);
        return static_cast<int64_t>(value);
    }

    // A number, whatever its type: 32-bit fields are floats, the others
    // integers (the sensor core sends no doubles)
    float AsNumber() const {
        if (type == WireType::kFixed32) return AsFloat();
        return static_cast<float>(AsInt());
    }
};

class ProtoReader {
  public:
    explicit ProtoReader(std::string_view data) : data_(data) {}

    // The next field; false at the end, or if the message is malformed
    // (then error() is true)
    bool Next(ProtoField* field) {
        if (pos_ >= data_.size() || error_) return false;
        uint64_t tag;
        if (!RawVarint(&tag)) return Fail();
        field->number = static_cast<uint32_t>(tag >> 3);
        field->type = static_cast<WireType>(tag & 7);
        field->bytes = {};
        switch (field->type) {
            case WireType::kVarint:
                if (!RawVarint(&field->value)) return Fail();
                return true;
            case WireType::kFixed32:
                return RawLittleEndian(&field->value, 4) || Fail();
            case WireType::kFixed64:
                return RawLittleEndian(&field->value, 8) || Fail();
            case WireType::kLength: {
                uint64_t size;
                if (!RawVarint(&size) || size > data_.size() - pos_) return Fail();
                field->bytes = data_.substr(pos_, size);
                pos_ += size;
                return true;
            }
            default:
                return Fail();
        }
    }

    bool error() const { return error_; }

  private:
    bool Fail() {
        error_ = true;
        return false;
    }

    bool RawVarint(uint64_t* value) {
        *value = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (pos_ >= data_.size()) return false;
            uint8_t byte = static_cast<uint8_t>(data_[pos_++]);
            *value |= uint64_t{byte & 0x7fu} << shift;
            if (!(byte & 0x80)) return true;
        }
        return false;
    }

    bool RawLittleEndian(uint64_t* value, size_t size) {
        if (size > data_.size() - pos_) return false;
        *value = 0;
        for (size_t i = 0; i < size; i++)
            *value |= uint64_t{static_cast<uint8_t>(data_[pos_ + i])} << (8 * i);
        pos_ += size;
        return true;
    }

    std::string_view data_;
    size_t pos_ = 0;
    bool error_ = false;
};

// Appends a repeated float field's values, packed or not
inline void AppendFloats(const ProtoField& field, std::vector<float>* out) {
    if (field.type == WireType::kFixed32) {
        out->push_back(field.AsFloat());
    } else if (field.type == WireType::kLength && field.bytes.size() % 4 == 0) {
        for (size_t i = 0; i < field.bytes.size(); i += 4) {
            float f;
            memcpy(&f, field.bytes.data() + i, sizeof(f));
            out->push_back(f);
        }
    }
}

}  // namespace gts6lwifi::sensors
