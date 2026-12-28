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
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "TrustedApp.h"

namespace gts6lwifi {

// Fetches the key that skeymast signs and checks authentication tokens with,
// for the fingerprint application, so that a fingerprint unlocks keys. It is
// encrypted all the way: by skeymast for a second application, authhat, and
// by that for the fingerprint one.
class TokenKey {
  public:
    using Opener = std::function<std::unique_ptr<TrustedApp>()>;

    TokenKey(Opener keymaster, Opener authhat)
        : mKeymaster(std::move(keymaster)), mAuthhat(std::move(authhat)) {}
    static TokenKey create();

    std::optional<std::vector<uint8_t>> fetch() const;

  private:
    const Opener mKeymaster;
    const Opener mAuthhat;
};

}  // namespace gts6lwifi
