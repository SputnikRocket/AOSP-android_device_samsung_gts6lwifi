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

#include "FakeSkeymast.h"

#include <algorithm>
#include <cstring>

#include <gtest/gtest.h>
#include <hardware/keymaster_defs.h>
#include <openssl/bytestring.h>
#include <openssl/mem.h>

namespace gts6lwifi::skeymast {

namespace {

constexpr CBS_ASN1_TAG explicitTag(unsigned number) {
    return CBS_ASN1_CONTEXT_SPECIFIC | CBS_ASN1_CONSTRUCTED | number;
}

std::optional<uint64_t> readNumber(CBS* cbs, unsigned tag) {
    CBS child;
    int present;
    uint64_t number;
    EXPECT_TRUE(CBS_get_optional_asn1(cbs, &child, &present, explicitTag(tag)));
    if (!present) return std::nullopt;
    EXPECT_TRUE(CBS_get_asn1_uint64(&child, &number));
    return number;
}

std::optional<Bytes> readBytes(CBS* cbs, unsigned tag) {
    CBS child, string;
    int present;
    EXPECT_TRUE(CBS_get_optional_asn1(cbs, &child, &present, explicitTag(tag)));
    if (!present) return std::nullopt;
    EXPECT_TRUE(CBS_get_asn1(&child, &string, CBS_ASN1_OCTETSTRING));
    return Bytes(CBS_data(&string), CBS_data(&string) + CBS_len(&string));
}

Params readParams(CBS* cbs, unsigned tag) {
    CBS child, set;
    int present;
    EXPECT_TRUE(CBS_get_optional_asn1(cbs, &child, &present, explicitTag(tag)));
    if (!present) return {};
    EXPECT_TRUE(CBS_get_asn1(&child, &set, CBS_ASN1_SET));
    Params params;
    while (CBS_len(&set) != 0) {
        CBS sequence;
        uint64_t number;
        if (!CBS_get_asn1(&set, &sequence, CBS_ASN1_SEQUENCE) ||
            !CBS_get_asn1_uint64(&sequence, &number)) {
            ADD_FAILURE() << "bad parameter";
            break;
        }
        Param param;
        param.tag = static_cast<uint32_t>(number);
        param.number = readNumber(&sequence, 0).value_or(0);
        param.blob = readBytes(&sequence, 1).value_or(Bytes());
        params.push_back(std::move(param));
    }
    return params;
}

ReceivedRequest read(std::span<const uint8_t> memory, uint64_t* pid) {
    uint64_t length;
    memcpy(&length, memory.data(), sizeof(length));
    CBS cbs, sequence;
    CBS_init(&cbs, memory.data() + sizeof(length), length);
    uint64_t version, keymasterVersion, command;
    EXPECT_TRUE(CBS_get_asn1(&cbs, &sequence, CBS_ASN1_SEQUENCE));
    EXPECT_EQ(CBS_len(&cbs), 0u);
    EXPECT_TRUE(CBS_get_asn1_uint64(&sequence, &version));
    EXPECT_EQ(version, 3u);
    EXPECT_TRUE(CBS_get_asn1_uint64(&sequence, &keymasterVersion));
    EXPECT_EQ(keymasterVersion, 40u);
    EXPECT_TRUE(CBS_get_asn1_uint64(&sequence, &command));
    EXPECT_TRUE(CBS_get_asn1_uint64(&sequence, pid));

    // In the order that they are in the message
    ReceivedRequest request;
    request.command = static_cast<uint32_t>(command);
    request.int0 = readNumber(&sequence, 0);
    request.long0 = readNumber(&sequence, 1);
    request.long1 = readNumber(&sequence, 2);
    request.bin0 = readBytes(&sequence, 3);
    request.bin1 = readBytes(&sequence, 4);
    request.key = readBytes(&sequence, 6);
    request.params = readParams(&sequence, 8);
    EXPECT_EQ(CBS_len(&sequence), 0u);
    return request;
}

void addNumber(CBB* cbb, unsigned tag, uint64_t number) {
    CBB child;
    ASSERT_TRUE(CBB_add_asn1(cbb, &child, explicitTag(tag)));
    ASSERT_TRUE(CBB_add_asn1_uint64(&child, number));
    ASSERT_TRUE(CBB_flush(cbb));
}

void addBytes(CBB* cbb, unsigned tag, const Bytes& bytes) {
    CBB child;
    ASSERT_TRUE(CBB_add_asn1(cbb, &child, explicitTag(tag)));
    ASSERT_TRUE(CBB_add_asn1_octet_string(&child, bytes.data(), bytes.size()));
    ASSERT_TRUE(CBB_flush(cbb));
}

void addParams(CBB* cbb, unsigned tag, const Params& params) {
    CBB child, set;
    ASSERT_TRUE(CBB_add_asn1(cbb, &child, explicitTag(tag)));
    ASSERT_TRUE(CBB_add_asn1(&child, &set, CBS_ASN1_SET));
    for (const Param& param : params) {
        CBB sequence;
        ASSERT_TRUE(CBB_add_asn1(&set, &sequence, CBS_ASN1_SEQUENCE));
        ASSERT_TRUE(CBB_add_asn1_uint64(&sequence, param.tag));
        const auto type = keymaster_tag_get_type(static_cast<keymaster_tag_t>(param.tag));
        if (type == KM_BYTES || type == KM_BIGNUM) {
            addBytes(&sequence, 1, param.blob);
        } else {
            addNumber(&sequence, 0, param.number);
        }
    }
    ASSERT_TRUE(CBB_flush(cbb));
}

Bytes write(const Response& response, uint32_t command, uint64_t pid) {
    bssl::ScopedCBB cbb;
    CBB sequence;
    uint8_t* der = nullptr;
    size_t size = 0;
    EXPECT_TRUE(CBB_init(cbb.get(), 0));
    EXPECT_TRUE(CBB_add_asn1(cbb.get(), &sequence, CBS_ASN1_SEQUENCE));
    EXPECT_TRUE(CBB_add_asn1_uint64(&sequence, 3));
    EXPECT_TRUE(CBB_add_asn1_uint64(&sequence, command));
    EXPECT_TRUE(CBB_add_asn1_uint64(&sequence, pid));
    EXPECT_TRUE(CBB_add_asn1_int64(&sequence, response.error));
    addNumber(&sequence, 0, response.int0);
    addNumber(&sequence, 1, response.long0);
    addBytes(&sequence, 2, response.bin0);
    addBytes(&sequence, 3, response.bin1);
    addParams(&sequence, 4, response.params);
    EXPECT_TRUE(CBB_finish(cbb.get(), &der, &size));
    bssl::UniquePtr<uint8_t> owner(der);

    const uint64_t length = size;
    Bytes message(sizeof(length));
    memcpy(message.data(), &length, sizeof(length));
    message.insert(message.end(), der, der + size);
    return message;
}

}  // namespace

class FakeSkeymast::App : public TrustedApp {
  public:
    explicit App(FakeSkeymast* fake) : mFake(fake) {}

    std::span<uint8_t> command(size_t size) override {
        mCommand.assign(size, 0);
        return mCommand;
    }
    std::span<uint8_t> response(size_t) override {
        ADD_FAILURE() << "only for other applications";
        return {};
    }
    std::span<const uint8_t> send(size_t responseSize) override {
        if (!mFake->mLoaded) return {};
        mResponse = mFake->answer(mCommand);
        EXPECT_LE(mResponse.size(), responseSize);
        mResponse.resize(responseSize);
        return mResponse;
    }
    std::span<const uint8_t> sendForAnswerOverCommand(size_t) override { return {}; }
    void clear() override {
        mCommand.clear();
        mResponse.clear();
    }

  private:
    FakeSkeymast* const mFake;
    Bytes mCommand;
    Bytes mResponse;
};

const Param* ReceivedRequest::find(uint32_t tag) const {
    const auto found = std::ranges::find(params, tag, &Param::tag);
    return found == params.end() ? nullptr : &*found;
}

void FakeSkeymast::handle(uint32_t command, Handler handler) {
    mHandlers[command] = std::move(handler);
}

std::shared_ptr<Skeymast> FakeSkeymast::client() {
    if (!mHandlers.contains(kConfigure)) handle(kConfigure, [](const auto&) { return Response(); });
    return std::make_shared<Skeymast>(
            [this]() -> std::unique_ptr<TrustedApp> {
                return mLoaded ? std::make_unique<App>(this) : nullptr;
            },
            SystemVersion{.buildType = "user",
                          .osVersion = 170000,
                          .osPatchLevel = 202612,
                          .vendorPatchLevel = 20261205});
}

std::vector<ReceivedRequest> FakeSkeymast::requests(uint32_t command) const {
    std::vector<ReceivedRequest> requests;
    std::ranges::copy_if(mRequests, std::back_inserter(requests),
                         [&](const auto& request) { return request.command == command; });
    return requests;
}

Bytes FakeSkeymast::answer(std::span<const uint8_t> command) {
    uint64_t pid = 0;
    mRequests.push_back(read(command, &pid));
    const ReceivedRequest& request = mRequests.back();
    const auto handler = mHandlers.find(request.command);
    Response response;
    if (handler == mHandlers.end()) {
        response.error = KM_ERROR_UNIMPLEMENTED;
    } else {
        response = handler->second(request);
    }
    return write(response, request.command, pid);
}

}  // namespace gts6lwifi::skeymast
