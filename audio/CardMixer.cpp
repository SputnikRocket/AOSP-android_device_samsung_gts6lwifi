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

#define LOG_TAG "AHAL_CardMixer"

#include "CardMixer.h"

#include <endian.h>

#include <android-base/logging.h>
#include <tinyalsa/mixer.h>

namespace aidl::android::hardware::audio::core::gts6lwifi {

namespace {

constexpr unsigned int kCard = 0;

struct mixer_ctl* findControl(struct mixer* mixer, const char* name) {
    struct mixer_ctl* ctl = mixer != nullptr ? mixer_get_ctl_by_name(mixer, name) : nullptr;
    if (ctl == nullptr) LOG(ERROR) << "no mixer control \"" << name << "\"";
    return ctl;
}

}  // namespace

CardMixer::CardMixer() : mMixer(mixer_open(kCard)) {
    if (mMixer == nullptr) LOG(ERROR) << "cannot open the mixer of card " << kCard;
}

CardMixer::~CardMixer() {
    if (mMixer != nullptr) mixer_close(mMixer);
}

bool CardMixer::has(const char* name) const {
    return mMixer != nullptr && mixer_get_ctl_by_name(mMixer, name) != nullptr;
}

bool CardMixer::setValue(const char* name, int value) {
    struct mixer_ctl* ctl = findControl(mMixer, name);
    if (ctl == nullptr) return false;
    bool ok = true;
    for (unsigned int i = 0; i < mixer_ctl_get_num_values(ctl); i++) {
        ok = mixer_ctl_set_value(ctl, i, value) == 0 && ok;
    }
    if (!ok) LOG(ERROR) << "cannot set \"" << name << "\" to " << value;
    return ok;
}

bool CardMixer::setEnum(const char* name, const char* value) {
    struct mixer_ctl* ctl = findControl(mMixer, name);
    if (ctl == nullptr) return false;
    if (mixer_ctl_set_enum_by_string(ctl, value) != 0) {
        LOG(ERROR) << "cannot set \"" << name << "\" to " << value;
        return false;
    }
    return true;
}

bool CardMixer::setBytes(const char* name, const uint8_t* data, size_t size) {
    struct mixer_ctl* ctl = findControl(mMixer, name);
    if (ctl == nullptr) return false;
    if (mixer_ctl_set_array(ctl, data, size) != 0) {
        LOG(ERROR) << "cannot write " << size << " bytes to \"" << name << "\"";
        return false;
    }
    return true;
}

std::vector<uint8_t> CardMixer::getBytes(const char* name) {
    struct mixer_ctl* ctl = findControl(mMixer, name);
    if (ctl == nullptr) return {};
    std::vector<uint8_t> data(mixer_ctl_get_num_values(ctl));
    if (mixer_ctl_get_array(ctl, data.data(), data.size()) != 0) {
        LOG(ERROR) << "cannot read \"" << name << "\"";
        return {};
    }
    return data;
}

bool CardMixer::setWord(const char* name, uint32_t value) {
    const uint32_t word = htobe32(value);
    return setBytes(name, reinterpret_cast<const uint8_t*>(&word), sizeof(word));
}

std::optional<uint32_t> CardMixer::getWord(const char* name) {
    struct mixer_ctl* ctl = findControl(mMixer, name);
    uint32_t word;
    if (ctl == nullptr) return std::nullopt;
    if (mixer_ctl_get_array(ctl, &word, sizeof(word)) != 0) {
        LOG(ERROR) << "cannot read \"" << name << "\"";
        return std::nullopt;
    }
    return be32toh(word);
}

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
