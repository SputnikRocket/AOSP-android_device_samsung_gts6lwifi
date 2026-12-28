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
#include <optional>
#include <vector>

struct mixer;

namespace aidl::android::hardware::audio::core::gts6lwifi {

// The sound card's controls, while an object lives: nothing may keep them open
// for longer, as the kernel can't take the card down before (SpeakerAmps.h).
// What can't be set or read is logged.
class CardMixer {
  public:
    CardMixer();
    ~CardMixer();

    CardMixer(const CardMixer&) = delete;
    CardMixer& operator=(const CardMixer&) = delete;

    bool has(const char* name) const;

    // All of a control's values
    bool setValue(const char* name, int value);
    bool setEnum(const char* name, const char* value);

    // A block of bytes, from its start
    bool setBytes(const char* name, const uint8_t* data, size_t size);

    // A block of bytes, whole; empty if it can't be read
    std::vector<uint8_t> getBytes(const char* name);

    // A word of a DSP's memory, which its control has in big-endian order
    bool setWord(const char* name, uint32_t value);
    std::optional<uint32_t> getWord(const char* name);

  private:
    struct mixer* const mMixer;
};

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
