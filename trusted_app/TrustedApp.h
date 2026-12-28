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

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include <android-base/unique_fd.h>

namespace gts6lwifi {

// A trusted application of the secure world, that commands are exchanged with.
class TrustedApp {
  public:
    virtual ~TrustedApp() = default;

    // The command's memory, of up to the size given to open(), zeroed. It is
    // written in place, and what follows it is the response's.
    virtual std::span<uint8_t> command(size_t size) = 0;

    // The response's memory behind that command, for what some applications
    // look for there before they answer. Without this it is zeroed.
    virtual std::span<uint8_t> response(size_t size) = 0;

    // Sends the command that was written last. The response stays readable
    // until the next command() or clear(); it is empty if sending failed.
    // Some applications answer over the command instead: the response is then
    // the command as they left it.
    virtual std::span<const uint8_t> send(size_t responseSize) = 0;
    virtual std::span<const uint8_t> sendForAnswerOverCommand(size_t responseSize) = 0;

    // Wipes the command and the response
    virtual void clear() = 0;
};

// An application reached through the kernel's QSEECOM TEE driver
// (/dev/tee*). qsee-app-loader has to have loaded it.
class QseecomApp : public TrustedApp {
  public:
    // bufferSize: of the longest command with its response, each rounded up to
    // kAlignment. Returns nullptr, with errno set, if there is no such
    // application, or not yet.
    static std::unique_ptr<TrustedApp> open(const std::string& name, size_t bufferSize);
    ~QseecomApp() override;

    std::span<uint8_t> command(size_t size) override;
    std::span<uint8_t> response(size_t size) override;
    std::span<const uint8_t> send(size_t responseSize) override;
    std::span<const uint8_t> sendForAnswerOverCommand(size_t responseSize) override;
    void clear() override;

    // Of commands and responses
    static constexpr size_t kAlignment = 64;

  private:
    // Memory that is shared with the kernel's driver
    struct SharedMemory {
        ~SharedMemory();
        bool allocate(int tee, size_t bytes);

        uint8_t* data = nullptr;
        size_t size = 0;
        int32_t id = -1;
    };

    QseecomApp() = default;
    bool openSession(const std::string& name);
    bool invoke(size_t responseSize, bool answersOverCommand);

    ::android::base::unique_fd mTee;
    SharedMemory mBuffer;
    uint32_t mSession = 0;
    size_t mCommandSize = 0;
    bool mResponseWritten = false;
    size_t mUsed = 0;  // of the buffer, since it was last wiped
};

}  // namespace gts6lwifi
