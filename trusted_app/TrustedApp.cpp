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

#define LOG_TAG "gts6lwifi-trusted-app"

#include "TrustedApp.h"

#include <fcntl.h>
#include <linux/tee.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#include <array>
#include <cstring>

#include <android-base/logging.h>

namespace gts6lwifi {

using ::android::base::unique_fd;

namespace {

// Newer than bionic's linux/tee.h
constexpr uint32_t kTeeImplIdQseecom = 5;

// The kernel numbers the TEEs from 0, and this SoC has one
constexpr int kMaxTeeDevices = 4;

constexpr size_t alignUp(size_t size) {
    return (size + QseecomApp::kAlignment - 1) & ~(QseecomApp::kAlignment - 1);
}

unique_fd openTee() {
    for (int i = 0; i < kMaxTeeDevices; i++) {
        const std::string path = "/dev/tee" + std::to_string(i);
        unique_fd fd(TEMP_FAILURE_RETRY(::open(path.c_str(), O_RDWR | O_CLOEXEC)));
        tee_ioctl_version_data version = {};
        if (fd.ok() && ioctl(fd.get(), TEE_IOC_VERSION, &version) == 0 &&
            version.impl_id == kTeeImplIdQseecom) {
            return fd;
        }
    }
    return {};
}

// The parameters follow the argument in memory, as the kernel wants them
template <typename Arg, size_t kParams>
struct ArgWithParams {
    alignas(8) std::array<uint8_t, sizeof(Arg) + kParams * sizeof(tee_ioctl_param)> storage = {};

    ArgWithParams() { arg()->num_params = kParams; }
    Arg* arg() { return reinterpret_cast<Arg*>(storage.data()); }
    tee_ioctl_param& param(size_t i) {
        return reinterpret_cast<tee_ioctl_param*>(storage.data() + sizeof(Arg))[i];
    }
    tee_ioctl_buf_data data() {
        return {.buf_ptr = reinterpret_cast<uintptr_t>(storage.data()), .buf_len = storage.size()};
    }
};

tee_ioctl_param memref(uint64_t type, size_t offset, size_t size, int32_t id) {
    return {.attr = type, .a = offset, .b = size, .c = static_cast<uint64_t>(id)};
}

}  // namespace

QseecomApp::SharedMemory::~SharedMemory() {
    if (data) munmap(data, size);
}

bool QseecomApp::SharedMemory::allocate(int tee, size_t bytes) {
    tee_ioctl_shm_alloc_data request = {};
    request.size = bytes;
    unique_fd fd(ioctl(tee, TEE_IOC_SHM_ALLOC, &request));
    if (!fd.ok()) return false;

    // The mapping keeps the memory after its file descriptor is closed
    void* mapping = mmap(nullptr, request.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd.get(), 0);
    if (mapping == MAP_FAILED) return false;

    data = static_cast<uint8_t*>(mapping);
    size = request.size;
    id = request.id;
    return true;
}

std::unique_ptr<TrustedApp> QseecomApp::open(const std::string& name, size_t bufferSize) {
    std::unique_ptr<QseecomApp> app(new QseecomApp());
    app->mTee = openTee();
    if (!app->mTee.ok() || !app->mBuffer.allocate(app->mTee.get(), bufferSize) ||
        !app->openSession(name)) {
        return nullptr;
    }
    return app;
}

QseecomApp::~QseecomApp() {
    // Closing the device closes the session
    clear();
}

bool QseecomApp::openSession(const std::string& name) {
    SharedMemory path;
    if (!path.allocate(mTee.get(), name.size() + 1)) return false;
    memcpy(path.data, name.c_str(), name.size() + 1);

    ArgWithParams<tee_ioctl_open_session_arg, 1> open;
    open.param(0) = memref(TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT, 0, name.size() + 1, path.id);
    tee_ioctl_buf_data data = open.data();
    if (ioctl(mTee.get(), TEE_IOC_OPEN_SESSION, &data) != 0) return false;

    mSession = open.arg()->session;
    return true;
}

void QseecomApp::clear() {
    if (mUsed) memset_explicit(mBuffer.data, 0, mUsed);
    mUsed = 0;
    mCommandSize = 0;
    mResponseWritten = false;
}

std::span<uint8_t> QseecomApp::command(size_t size) {
    clear();
    if (alignUp(size) > mBuffer.size) return {};
    mCommandSize = alignUp(size);
    mUsed = size;
    return {mBuffer.data, size};
}

std::span<uint8_t> QseecomApp::response(size_t size) {
    if (!mCommandSize || size > mBuffer.size - mCommandSize) return {};
    mUsed = mCommandSize + size;
    mResponseWritten = true;
    return {mBuffer.data + mCommandSize, size};
}

bool QseecomApp::invoke(size_t responseSize, bool answersOverCommand) {
    if (!mCommandSize || mCommandSize > mBuffer.size ||
        alignUp(responseSize) > mBuffer.size - mCommandSize) {
        LOG(ERROR) << "a command of " << mCommandSize << " and a response of " << responseSize
                   << " bytes don't fit";
        return false;
    }
    mUsed = mCommandSize + alignUp(responseSize);

    ArgWithParams<tee_ioctl_invoke_arg, 2> invoke;
    invoke.arg()->session = mSession;
    invoke.param(0) = memref(answersOverCommand ? TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INOUT
                                                : TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT,
                             0, mCommandSize, mBuffer.id);
    invoke.param(1) = memref(mResponseWritten ? TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INOUT
                                              : TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_OUTPUT,
                             mCommandSize, alignUp(responseSize), mBuffer.id);
    tee_ioctl_buf_data data = invoke.data();
    // Not repeated if a signal interrupts it: the application may have run
    if (ioctl(mTee.get(), TEE_IOC_INVOKE, &data) != 0) {
        PLOG(ERROR) << "sending a command failed";
        return false;
    }
    return true;
}

std::span<const uint8_t> QseecomApp::send(size_t responseSize) {
    if (!invoke(responseSize, false)) return {};
    return {mBuffer.data + mCommandSize, responseSize};
}

std::span<const uint8_t> QseecomApp::sendForAnswerOverCommand(size_t responseSize) {
    if (!invoke(responseSize, true)) return {};
    return {mBuffer.data, mCommandSize};
}

}  // namespace gts6lwifi
