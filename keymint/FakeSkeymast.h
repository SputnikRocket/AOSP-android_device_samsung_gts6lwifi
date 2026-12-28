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

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Messages.h"
#include "Skeymast.h"
#include "TrustedApp.h"

namespace gts6lwifi::skeymast {

// A request as the application reads it: a copy of its data
struct ReceivedRequest {
    uint32_t command = 0;
    std::optional<uint64_t> int0;
    std::optional<uint64_t> long0;
    std::optional<uint64_t> long1;
    std::optional<Bytes> bin0;
    std::optional<Bytes> bin1;
    std::optional<Bytes> key;
    Params params;

    const Param* find(uint32_t tag) const;
};

// Stands in for the application, for tests. It answers a command by its
// handler, or with an error if there is none, and keeps the requests.
class FakeSkeymast {
  public:
    using Handler = std::function<Response(const ReceivedRequest&)>;

    void handle(uint32_t command, Handler handler);
    // As if it was unloaded, or loaded again
    void setLoaded(bool loaded) { mLoaded = loaded; }

    std::shared_ptr<Skeymast> client();
    const std::vector<ReceivedRequest>& requests() const { return mRequests; }
    std::vector<ReceivedRequest> requests(uint32_t command) const;

  private:
    class App;

    Bytes answer(std::span<const uint8_t> command);

    std::map<uint32_t, Handler> mHandlers;
    std::vector<ReceivedRequest> mRequests;
    bool mLoaded = true;
};

}  // namespace gts6lwifi::skeymast
