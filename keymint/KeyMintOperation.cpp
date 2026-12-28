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

#include "KeyMintOperation.h"

#include <hardware/keymaster_defs.h>

namespace gts6lwifi {

using keymint::ErrorCode;
using keymint::HardwareAuthToken;
using secureclock::TimeStampToken;
using skeymast::Bytes;
using skeymast::Param;
using skeymast::Params;
using skeymast::Request;
using skeymast::Response;

namespace {

// The most data stock puts in a command
constexpr size_t kMaxData = 0x17c00;

// Samsung's tag for a verification token
constexpr uint32_t kTagVerificationToken = KM_BYTES | 5200;

std::optional<Params> tokenParams(const std::optional<HardwareAuthToken>& authToken,
                                  const std::optional<TimeStampToken>& timeStampToken) {
    Params params;
    if (authToken) params.push_back(Param::of(KM_TAG_AUTH_TOKEN, toBytes(*authToken)));
    if (timeStampToken) {
        std::optional<Bytes> token = toBytes(*timeStampToken);
        if (!token) return std::nullopt;
        params.push_back(Param::of(kTagVerificationToken, std::move(*token)));
    }
    return params;
}

}  // namespace

KeyMintOperation::KeyMintOperation(std::shared_ptr<skeymast::Skeymast> app, uint64_t handle)
    : mApp(std::move(app)), mHandle(handle) {}

KeyMintOperation::~KeyMintOperation() {
    abort();
}

std::optional<Response> KeyMintOperation::send(const Request& request) {
    std::optional<Response> response = mApp->call(request);
    if (!response || response->error || request.command == skeymast::kFinish) mActive = false;
    return response;
}

ndk::ScopedAStatus KeyMintOperation::updateAll(Data* data, const Params& params,
                                               std::vector<uint8_t>* output) {
    while (!data->empty()) {
        const Data piece = data->first(std::min(data->size(), kMaxData));
        std::optional<Response> response = send({
                .command = skeymast::kUpdate,
                .long0 = mHandle,
                .bin0 = piece,
                .params = params,
        });
        if (!response || response->error) return toStatus(response);
        output->insert(output->end(), response->bin0.begin(), response->bin0.end());

        // It may keep back a part of a block, which finish then gets
        if (response->int0 == 0) break;
        if (response->int0 > piece.size()) {
            mActive = false;
            return toStatus(ErrorCode::UNKNOWN_ERROR);
        }
        *data = data->subspan(response->int0);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus KeyMintOperation::updateAad(const std::vector<uint8_t>& input,
                                               const std::optional<HardwareAuthToken>& authToken,
                                               const std::optional<TimeStampToken>& timeStampToken) {
    std::lock_guard lock(mLock);
    if (!mActive) return toStatus(ErrorCode::INVALID_OPERATION_HANDLE);

    std::optional<Params> params = tokenParams(authToken, timeStampToken);
    if (!params) return toStatus(ErrorCode::UNKNOWN_ERROR);
    params->push_back(Param::of(KM_TAG_ASSOCIATED_DATA, input));
    return toStatus(send({
            .command = skeymast::kUpdate,
            .long0 = mHandle,
            .bin0 = Data(),
            .params = std::move(params),
    }));
}

ndk::ScopedAStatus KeyMintOperation::update(const std::vector<uint8_t>& input,
                                            const std::optional<HardwareAuthToken>& authToken,
                                            const std::optional<TimeStampToken>& timeStampToken,
                                            std::vector<uint8_t>* output) {
    std::lock_guard lock(mLock);
    if (!mActive) return toStatus(ErrorCode::INVALID_OPERATION_HANDLE);

    std::optional<Params> params = tokenParams(authToken, timeStampToken);
    if (!params) return toStatus(ErrorCode::UNKNOWN_ERROR);

    output->clear();
    // What the application kept back last time comes first
    mPending.insert(mPending.end(), input.begin(), input.end());
    Data data(mPending);
    ndk::ScopedAStatus status = updateAll(&data, *params, output);
    mPending.erase(mPending.begin(), mPending.end() - static_cast<ptrdiff_t>(data.size()));
    return status;
}

ndk::ScopedAStatus KeyMintOperation::finish(
        const std::optional<std::vector<uint8_t>>& input,
        const std::optional<std::vector<uint8_t>>& signature,
        const std::optional<HardwareAuthToken>& authToken,
        const std::optional<TimeStampToken>& timeStampToken,
        const std::optional<std::vector<uint8_t>>& confirmationToken,
        std::vector<uint8_t>* output) {
    std::lock_guard lock(mLock);
    if (!mActive) return toStatus(ErrorCode::INVALID_OPERATION_HANDLE);

    std::optional<Params> params = tokenParams(authToken, timeStampToken);
    if (!params) return toStatus(ErrorCode::UNKNOWN_ERROR);

    output->clear();
    if (input) mPending.insert(mPending.end(), input->begin(), input->end());
    Data data(mPending);
    if (data.size() > kMaxData) {
        ndk::ScopedAStatus status = updateAll(&data, *params, output);
        if (!status.isOk()) return status;
    }
    if (confirmationToken) {
        params->push_back(Param::of(KM_TAG_CONFIRMATION_TOKEN, *confirmationToken));
    }

    std::optional<Response> response = send({
            .command = skeymast::kFinish,
            .long0 = mHandle,
            .bin0 = data,
            .bin1 = signature ? std::optional<Data>(*signature) : std::nullopt,
            .params = std::move(params),
    });
    mPending.clear();
    if (response && !response->error) {
        output->insert(output->end(), response->bin0.begin(), response->bin0.end());
    } else {
        output->clear();
    }
    return toStatus(response);
}

ndk::ScopedAStatus KeyMintOperation::abort() {
    std::lock_guard lock(mLock);
    if (!mActive) return toStatus(ErrorCode::INVALID_OPERATION_HANDLE);
    mActive = false;
    return toStatus(mApp->call({.command = skeymast::kAbort, .long0 = mHandle}));
}

}  // namespace gts6lwifi
