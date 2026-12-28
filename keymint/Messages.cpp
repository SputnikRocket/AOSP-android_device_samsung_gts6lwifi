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

#include "Messages.h"

#include <algorithm>
#include <cstring>
#include <limits>

#include <openssl/bytestring.h>
#include <openssl/mem.h>

namespace gts6lwifi::skeymast {

namespace {

constexpr uint64_t kVersion = 3;
constexpr uint64_t kKeymasterVersion = 40;
constexpr uint64_t kTrustedEnvironment = 1;  // keymaster's security level

// More than stock's library takes
constexpr size_t kMaxParams = 100;

constexpr CBS_ASN1_TAG explicitTag(unsigned number) {
    return CBS_ASN1_CONTEXT_SPECIFIC | CBS_ASN1_CONSTRUCTED | number;
}

// BIGNUM and BYTES, by the type in the tag's upper four bits
constexpr bool hasBlob(uint32_t tag) {
    return tag >> 28 == 8 || tag >> 28 == 9;
}

bool addNumber(CBB* cbb, unsigned tag, const std::optional<uint64_t>& number) {
    CBB child;
    return !number || (CBB_add_asn1(cbb, &child, explicitTag(tag)) &&
                       CBB_add_asn1_uint64(&child, *number) && CBB_flush(cbb));
}

bool addBytes(CBB* cbb, unsigned tag, Request::Data bytes) {
    CBB child;
    return CBB_add_asn1(cbb, &child, explicitTag(tag)) &&
           CBB_add_asn1_octet_string(&child, bytes.data(), bytes.size()) && CBB_flush(cbb);
}

bool addBytes(CBB* cbb, unsigned tag, const std::optional<Request::Data>& bytes) {
    return !bytes || addBytes(cbb, tag, *bytes);
}

bool addParams(CBB* cbb, unsigned tag, const std::optional<Params>& params) {
    if (!params) return true;
    CBB child, set;
    if (!CBB_add_asn1(cbb, &child, explicitTag(tag)) ||
        !CBB_add_asn1(&child, &set, CBS_ASN1_SET)) {
        return false;
    }
    for (const Param& param : *params) {
        CBB sequence;
        if (!CBB_add_asn1(&set, &sequence, CBS_ASN1_SEQUENCE) ||
            !CBB_add_asn1_uint64(&sequence, param.tag) ||
            !(hasBlob(param.tag) ? addBytes(&sequence, 1, Request::Data(param.blob))
                                 : addNumber(&sequence, 0, param.number))) {
            return false;
        }
    }
    return CBB_flush_asn1_set_of(&set) && CBB_flush(cbb);
}

// Optional elements are left as they are if they are absent
bool getNumber(CBS* cbs, unsigned tag, uint64_t* number) {
    CBS child;
    int present;
    if (!CBS_get_optional_asn1(cbs, &child, &present, explicitTag(tag))) return false;
    return !present || (CBS_get_asn1_uint64(&child, number) && CBS_len(&child) == 0);
}

bool getBytes(CBS* cbs, unsigned tag, Bytes* bytes) {
    CBS child, string;
    int present;
    if (!CBS_get_optional_asn1(cbs, &child, &present, explicitTag(tag))) return false;
    if (!present) return true;
    if (!CBS_get_asn1(&child, &string, CBS_ASN1_OCTETSTRING) || CBS_len(&child) != 0) return false;
    bytes->assign(CBS_data(&string), CBS_data(&string) + CBS_len(&string));
    return true;
}

bool getParams(CBS* cbs, unsigned tag, Params* params) {
    CBS child, set;
    int present;
    if (!CBS_get_optional_asn1(cbs, &child, &present, explicitTag(tag))) return false;
    if (!present) return true;
    if (!CBS_get_asn1(&child, &set, CBS_ASN1_SET) || CBS_len(&child) != 0) return false;
    while (CBS_len(&set) != 0) {
        CBS sequence;
        uint64_t number;
        Param param;
        if (params->size() == kMaxParams || !CBS_get_asn1(&set, &sequence, CBS_ASN1_SEQUENCE) ||
            !CBS_get_asn1_uint64(&sequence, &number) ||
            number > std::numeric_limits<uint32_t>::max() ||
            !getNumber(&sequence, 0, &param.number) || !getBytes(&sequence, 1, &param.blob) ||
            CBS_len(&sequence) != 0) {
            return false;
        }
        param.tag = static_cast<uint32_t>(number);
        params->push_back(std::move(param));
    }
    return true;
}

}  // namespace

bool encode(const Request& request, uint32_t pid, std::span<uint8_t> memory) {
    uint64_t length = 0;
    if (memory.size() <= sizeof(length)) return false;

    // Written straight to where the application reads it, without growing
    std::span<uint8_t> der = memory.subspan(sizeof(length));
    CBB cbb, sequence;
    size_t size = 0;
    const std::optional<uint64_t> int0 =
            request.int0 ? std::optional<uint64_t>(*request.int0) : std::nullopt;
    if (!CBB_init_fixed(&cbb, der.data(), der.size()) ||
        !CBB_add_asn1(&cbb, &sequence, CBS_ASN1_SEQUENCE) ||
        !CBB_add_asn1_uint64(&sequence, kVersion) ||
        !CBB_add_asn1_uint64(&sequence, kKeymasterVersion) ||
        !CBB_add_asn1_uint64(&sequence, request.command) || !CBB_add_asn1_uint64(&sequence, pid) ||
        !addNumber(&sequence, 0, int0) || !addNumber(&sequence, 1, request.long0) ||
        !addNumber(&sequence, 2, request.long1) || !addBytes(&sequence, 3, request.bin0) ||
        !addBytes(&sequence, 4, request.bin1) || !addBytes(&sequence, 6, request.key) ||
        !addParams(&sequence, 8, request.params) || !CBB_finish(&cbb, nullptr, &size)) {
        CBB_cleanup(&cbb);
        return false;
    }

    length = size;
    memcpy(memory.data(), &length, sizeof(length));
    return true;
}

std::optional<Response> decode(std::span<const uint8_t> memory, uint32_t command, uint32_t pid) {
    uint64_t length;
    if (memory.size() < sizeof(length)) return std::nullopt;
    memcpy(&length, memory.data(), sizeof(length));
    if (length > memory.size() - sizeof(length)) return std::nullopt;

    CBS cbs, sequence;
    CBS_init(&cbs, memory.data() + sizeof(length), length);
    uint64_t version, answered, forPid;
    int64_t error;
    if (!CBS_get_asn1(&cbs, &sequence, CBS_ASN1_SEQUENCE) ||
        !CBS_get_asn1_uint64(&sequence, &version) || !CBS_get_asn1_uint64(&sequence, &answered) ||
        !CBS_get_asn1_uint64(&sequence, &forPid) || !CBS_get_asn1_int64(&sequence, &error) ||
        answered != command || forPid != pid || error < std::numeric_limits<int32_t>::min() ||
        error > std::numeric_limits<int32_t>::max()) {
        return std::nullopt;
    }

    Response response;
    response.error = static_cast<int32_t>(error);
    uint64_t int0 = 0;
    // The application's log may follow, which is of no use here
    if (!getNumber(&sequence, 0, &int0) || int0 > std::numeric_limits<uint32_t>::max() ||
        !getNumber(&sequence, 1, &response.long0) || !getBytes(&sequence, 2, &response.bin0) ||
        !getBytes(&sequence, 3, &response.bin1) || !getParams(&sequence, 4, &response.params)) {
        return std::nullopt;
    }
    response.int0 = static_cast<uint32_t>(int0);
    return response;
}

std::optional<Bytes> encode(const VerificationToken& token) {
    bssl::ScopedCBB cbb;
    CBB sequence;
    uint8_t* der;
    size_t size;
    // No parameters: KeyMint's timestamp tokens have none
    if (!CBB_init(cbb.get(), 96) || !CBB_add_asn1(cbb.get(), &sequence, CBS_ASN1_SEQUENCE) ||
        !CBB_add_asn1_uint64(&sequence, token.challenge) ||
        !CBB_add_asn1_uint64(&sequence, token.timestamp) ||
        !CBB_add_asn1_uint64(&sequence, kTrustedEnvironment) ||
        !addBytes(&sequence, 1, Request::Data(token.mac)) ||
        !CBB_finish(cbb.get(), &der, &size)) {
        return std::nullopt;
    }
    bssl::UniquePtr<uint8_t> owned(der);
    return Bytes(der, der + size);
}

std::optional<VerificationToken> decodeVerificationToken(std::span<const uint8_t> der) {
    CBS cbs, sequence;
    CBS_init(&cbs, der.data(), der.size());
    VerificationToken token;
    uint64_t securityLevel;
    Params params;
    if (!CBS_get_asn1(&cbs, &sequence, CBS_ASN1_SEQUENCE) ||
        !CBS_get_asn1_uint64(&sequence, &token.challenge) ||
        !CBS_get_asn1_uint64(&sequence, &token.timestamp) ||
        !CBS_get_asn1_uint64(&sequence, &securityLevel) || !getParams(&sequence, 0, &params) ||
        !getBytes(&sequence, 1, &token.mac)) {
        return std::nullopt;
    }
    return token;
}

}  // namespace gts6lwifi::skeymast
