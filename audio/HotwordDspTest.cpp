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

// The hotword's DSP against a stand-in for the sound card: how it starts, what
// a stream reads after a detection, and how it ends in each state.

#include "HotwordDsp.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <future>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <tinycompress/tinycompress.h>

#include "CardMixer.h"

using namespace std::chrono_literals;

namespace {

constexpr char kCommand[] = "DSP1 Voice Ctrl 13000d SCCMANAGEACKCTRL";
constexpr char kStatus[] = "DSP1 Voice Ctrl 13000d SCC_STATUS";
constexpr char kModelData[] = "DSP1 Voice Ctrl 41 HOTWORD_MODEL_DATA";

// The codec, as the kernel shows it
struct FakeCodec {
    std::mutex lock;
    std::condition_variable changed;
    bool hasFirmware = true;
    bool gone = false;  // the sound card, with the ADSP
    bool open = false;
    bool running = false;
    int opened = 0;
    int preloads = 0;
    std::vector<int> commands;
    std::vector<uint8_t> model;
    std::map<std::string, uint32_t> words;
    size_t heard = 0;  // bytes that wait to be read
    uint8_t next = 0;  // the next one's value

    void trigger(size_t bytes) {
        std::lock_guard l(lock);
        words[kStatus] = 1 << 17;
        words["DSP1 Voice Ctrl 13000d VTE2_PHRASESCORE"] = 87;
        words["DSP1 Voice Ctrl 13000d VTE2_CAPDELAYMS"] = 0;
        words["DSP1 Voice Ctrl 13000d VTE2_CAPPREAMBLEMS"] = 1500;
        heard += bytes;
        changed.notify_all();
    }

    void setGone(bool value) {
        std::lock_guard l(lock);
        gone = value;
        running = false;
        changed.notify_all();
    }

    int count(const int FakeCodec::*counter) {
        std::lock_guard l(lock);
        return this->*counter;
    }

    bool sent(int command) {
        std::lock_guard l(lock);
        return std::find(commands.begin(), commands.end(), command) != commands.end();
    }
};

FakeCodec* sCodec = nullptr;

}  // namespace

struct compress {};
static struct compress sStream;

struct compress* compress_open(unsigned int card, unsigned int device, unsigned int flags,
                               struct compr_config* config) {
    EXPECT_EQ(card, 0u);
    EXPECT_EQ(device, 9u);
    EXPECT_EQ(flags, static_cast<unsigned int>(COMPRESS_OUT));
    EXPECT_EQ(config->fragment_size % 3, 0u);
    std::lock_guard l(sCodec->lock);
    EXPECT_FALSE(sCodec->open);
    sCodec->open = true;
    sCodec->opened++;
    return &sStream;
}

void compress_close(struct compress*) {
    std::lock_guard l(sCodec->lock);
    EXPECT_TRUE(sCodec->open);
    sCodec->open = sCodec->running = false;
    sCodec->heard = 0;
}

int is_compress_ready(struct compress*) {
    std::lock_guard l(sCodec->lock);
    return !sCodec->gone;
}

int compress_start(struct compress*) {
    std::lock_guard l(sCodec->lock);
    sCodec->running = true;
    return 0;
}

int compress_stop(struct compress*) {
    std::lock_guard l(sCodec->lock);
    sCodec->running = false;
    sCodec->changed.notify_all();
    return 0;
}

int compress_wait(struct compress*, int) {
    std::unique_lock l(sCodec->lock);
    sCodec->changed.wait(l, [] { return !sCodec->running || sCodec->heard > 0; });
    return sCodec->running ? 0 : -1;
}

int compress_read(struct compress*, void* buffer, unsigned int size) {
    std::unique_lock l(sCodec->lock);
    sCodec->changed.wait(l, [size] { return !sCodec->running || sCodec->heard >= size; });
    if (!sCodec->running) return -1;
    for (unsigned int i = 0; i < size; i++) {
        static_cast<uint8_t*>(buffer)[i] = sCodec->next++;
    }
    sCodec->heard -= size;
    return static_cast<int>(size);
}

void compress_set_max_poll_wait(struct compress*, int) {}

const char* compress_get_error(struct compress*) {
    return "stand-in";
}

namespace aidl::android::hardware::audio::core::gts6lwifi {

CardMixer::CardMixer() : mMixer(nullptr) {}
CardMixer::~CardMixer() {}

bool CardMixer::has(const char* name) const {
    std::lock_guard l(sCodec->lock);
    return mMixer == nullptr && !sCodec->gone && sCodec->hasFirmware &&
           strcmp(name, kModelData) == 0;
}

bool CardMixer::setValue(const char* name, int value) {
    std::lock_guard l(sCodec->lock);
    if (sCodec->gone) return false;
    if (strcmp(name, kCommand) == 0) {
        EXPECT_TRUE(sCodec->open);
        sCodec->commands.push_back(value);
        if (value == 1 << 7) sCodec->words[kStatus] = 0;
    }
    if (strcmp(name, "DSP1 Preload Switch") == 0 && value == 1) sCodec->preloads++;
    return true;
}

bool CardMixer::setEnum(const char*, const char*) {
    std::lock_guard l(sCodec->lock);
    return !sCodec->gone;
}

bool CardMixer::setBytes(const char* name, const uint8_t* data, size_t size) {
    std::lock_guard l(sCodec->lock);
    if (sCodec->gone) return false;
    if (strcmp(name, kModelData) == 0) sCodec->model.assign(data, data + size);
    return true;
}

bool CardMixer::setWord(const char* name, uint32_t value) {
    std::lock_guard l(sCodec->lock);
    sCodec->words[name] = value;
    return !sCodec->gone;
}

std::optional<uint32_t> CardMixer::getWord(const char* name) {
    std::lock_guard l(sCodec->lock);
    if (sCodec->gone) return std::nullopt;
    return sCodec->words[name];
}

namespace {

constexpr int kStartEngine = 1 << 2;
constexpr int kAckTrigger = 1 << 7;
constexpr int kStopStreaming = 1 << 13;

class HotwordDspTest : public ::testing::Test {
  protected:
    HotwordDspTest() { sCodec = &mCodec; }

    bool load() { return mDsp.load(mModel.data(), mModel.size()); }

    // Listens, for the future to have the detection
    bool listen(bool captures, std::future<HotwordDsp::Detection>* future) {
        auto promise = std::make_shared<std::promise<HotwordDsp::Detection>>();
        *future = promise->get_future();
        return mDsp.listen(captures, [promise](const HotwordDsp::Detection& detection) {
            promise->set_value(detection);
        });
    }

    bool closes() {
        for (int i = 0; i < 200; i++) {
            {
                std::lock_guard l(mCodec.lock);
                if (!mCodec.open) return true;
            }
            std::this_thread::sleep_for(10ms);
        }
        return false;
    }

    const std::vector<uint8_t> mModel{1, 2, 3, 4, 5};
    FakeCodec mCodec;
    HotwordDsp mDsp{std::make_shared<MicInput>()};
};

TEST_F(HotwordDspTest, TakesAModel) {
    ASSERT_TRUE(load());
    ASSERT_EQ(mCodec.model.size(), 90560u);
    EXPECT_EQ(mCodec.model[4], 5);
    EXPECT_EQ(mCodec.model[5], 0);
}

TEST_F(HotwordDspTest, RefusesWhatDoesNotFit) {
    EXPECT_FALSE(mDsp.load(mModel.data(), 0));
    const std::vector<uint8_t> large(90561);
    EXPECT_FALSE(mDsp.load(large.data(), large.size()));
    std::future<HotwordDsp::Detection> heard;
    EXPECT_FALSE(listen(false, &heard));
}

TEST_F(HotwordDspTest, NeedsTheFirmware) {
    mCodec.hasFirmware = false;
    EXPECT_FALSE(load());
}

TEST_F(HotwordDspTest, HearsWithoutCapture) {
    ASSERT_TRUE(load());
    std::future<HotwordDsp::Detection> heard;
    ASSERT_TRUE(listen(false, &heard));
    EXPECT_TRUE(mCodec.sent(kStartEngine));
    mCodec.trigger(48000);
    ASSERT_EQ(heard.wait_for(5s), std::future_status::ready);
    const auto detection = heard.get();
    EXPECT_EQ(detection.score, 87);
    EXPECT_EQ(detection.capturePreambleMs, 1500);
    EXPECT_TRUE(closes());
    EXPECT_TRUE(mCodec.sent(kAckTrigger));
    EXPECT_TRUE(mCodec.sent(kStopStreaming));
    EXPECT_FALSE(mDsp.openCapture());
}

TEST_F(HotwordDspTest, KeepsWhatItHeard) {
    ASSERT_TRUE(load());
    std::future<HotwordDsp::Detection> heard;
    ASSERT_TRUE(listen(true, &heard));
    EXPECT_FALSE(mDsp.openCapture());  // nothing yet
    mCodec.trigger(786 * 10);
    ASSERT_EQ(heard.wait_for(5s), std::future_status::ready);
    ASSERT_TRUE(mDsp.openCapture());
    EXPECT_FALSE(mDsp.openCapture());
    // Reads that aren't a multiple of the DSP's words
    uint8_t expected = 0;
    for (int i = 0; i < 10; i++) {
        uint8_t buffer[640];
        ASSERT_EQ(mDsp.readCapture(buffer, sizeof(buffer)), sizeof(buffer));
        for (uint8_t byte : buffer) ASSERT_EQ(byte, expected++);
    }
    mDsp.closeCapture();
    EXPECT_TRUE(closes());
}

TEST_F(HotwordDspTest, ListensAgainAfterTheCapture) {
    ASSERT_TRUE(load());
    std::future<HotwordDsp::Detection> first, second;
    ASSERT_TRUE(listen(true, &first));
    mCodec.trigger(786);
    ASSERT_EQ(first.wait_for(5s), std::future_status::ready);
    ASSERT_TRUE(mDsp.openCapture());
    ASSERT_TRUE(listen(true, &second));
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(mCodec.count(&FakeCodec::opened), 1);
    mDsp.closeCapture();
    for (int i = 0; i < 200 && mCodec.count(&FakeCodec::opened) < 2; i++)
        std::this_thread::sleep_for(10ms);
    std::this_thread::sleep_for(50ms);
    mCodec.trigger(786);
    ASSERT_EQ(second.wait_for(5s), std::future_status::ready);
}

TEST_F(HotwordDspTest, StopsAndStartsAgain) {
    ASSERT_TRUE(load());
    for (int i = 0; i < 20; i++) {
        std::future<HotwordDsp::Detection> heard;
        ASSERT_TRUE(listen(i % 2 == 0, &heard));
        mDsp.stopListening();
    }
    EXPECT_TRUE(closes());
    EXPECT_EQ(mCodec.count(&FakeCodec::preloads), 1);
}

TEST_F(HotwordDspTest, UnloadEndsAStreamThatReads) {
    ASSERT_TRUE(load());
    std::future<HotwordDsp::Detection> heard;
    ASSERT_TRUE(listen(true, &heard));
    mCodec.trigger(786);
    ASSERT_EQ(heard.wait_for(5s), std::future_status::ready);
    ASSERT_TRUE(mDsp.openCapture());
    auto reader = std::async(std::launch::async, [this] {
        uint8_t buffer[640];
        while (mDsp.readCapture(buffer, sizeof(buffer)) == sizeof(buffer)) {
        }
    });
    std::this_thread::sleep_for(50ms);
    mDsp.unload();
    ASSERT_EQ(reader.wait_for(5s), std::future_status::ready);
    mDsp.closeCapture();
    EXPECT_TRUE(closes());
}

TEST_F(HotwordDspTest, ListensOnAfterTheSoundCardWasGone) {
    ASSERT_TRUE(load());
    std::future<HotwordDsp::Detection> heard;
    ASSERT_TRUE(listen(false, &heard));
    mCodec.setGone(true);
    std::this_thread::sleep_for(200ms);
    mCodec.setGone(false);
    std::this_thread::sleep_for(1500ms);
    EXPECT_EQ(mCodec.count(&FakeCodec::preloads), 2);
    mCodec.trigger(786);
    ASSERT_EQ(heard.wait_for(5s), std::future_status::ready);
}

}  // namespace

}  // namespace aidl::android::hardware::audio::core::gts6lwifi
