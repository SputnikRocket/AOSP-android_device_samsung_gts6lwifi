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
#include <optional>
#include <span>
#include <vector>

namespace gts6lwifi::skeymast {

// The messages of Samsung's keymaster and Gatekeeper application, skeymast,
// in DER. bringup-notes/trusted-app-protocols.md describes them.

using Bytes = std::vector<uint8_t>;

// A keymaster 4 parameter. BIGNUM and BYTES tags have a blob, others a number.
struct Param {
    uint32_t tag = 0;
    uint64_t number = 0;
    Bytes blob;

    static Param of(uint32_t tag, uint64_t number) { return {tag, number, {}}; }
    static Param of(uint32_t tag, Bytes blob) { return {tag, 0, std::move(blob)}; }
    bool operator==(const Param&) const = default;
};
using Params = std::vector<Param>;

// Refers to the caller's data, passwords among it, rather than copy it
struct Request {
    using Data = std::span<const uint8_t>;

    uint32_t command = 0;
    std::optional<uint32_t> int0 = std::nullopt;
    std::optional<uint64_t> long0 = std::nullopt;
    std::optional<uint64_t> long1 = std::nullopt;
    std::optional<Data> bin0 = std::nullopt;
    std::optional<Data> bin1 = std::nullopt;
    std::optional<Data> key = std::nullopt;
    std::optional<Params> params = std::nullopt;
};

struct Response {
    int32_t error = 0;
    uint32_t int0 = 0;
    uint64_t long0 = 0;
    Bytes bin0;
    Bytes bin1;
    Params params;
};

// Writes the request, with its length before it, for the process pid. Returns
// false if the memory is too small.
bool encode(const Request& request, uint32_t pid, std::span<uint8_t> memory);

// Reads the response to a command of the process pid
std::optional<Response> decode(std::span<const uint8_t> memory, uint32_t command, uint32_t pid);

// A verification token: what the application's clock said, for the same
// application to check
struct VerificationToken {
    uint64_t challenge = 0;
    uint64_t timestamp = 0;
    Bytes mac;
};
std::optional<Bytes> encode(const VerificationToken& token);
std::optional<VerificationToken> decodeVerificationToken(std::span<const uint8_t> der);

}  // namespace gts6lwifi::skeymast
