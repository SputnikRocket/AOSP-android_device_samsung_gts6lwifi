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

#include <android-base/unique_fd.h>
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <unistd.h>

#include <vector>

#include "RawFrame.h"

namespace gts6lwifi {

namespace {

// Shared memory with some content
::android::base::unique_fd makeBuffer(const std::vector<uint8_t>& content) {
    ::android::base::unique_fd fd(memfd_create("raw", MFD_CLOEXEC));
    EXPECT_EQ(write(fd.get(), content.data(), content.size()),
              static_cast<ssize_t>(content.size()));
    return fd;
}

}  // namespace

TEST(RawFrameTest, Unpacks) {
    // Two lines of 4 pixels, with 3 bytes between them
    const ::android::base::unique_fd fd = makeBuffer({
            0xff, 0x00, 0x80, 0x01, 0b11'00'01'11, 0xee, 0xee, 0xee,  //
            0x10, 0x20, 0x30, 0x40, 0b00'01'10'00, 0xee, 0xee, 0xee,
    });
    const auto frame = RawFrame::map(fd.get(), {4, 2}, 8);
    ASSERT_NE(frame, nullptr);

    std::vector<uint16_t> pixels(2 * 6, 0xffff);
    ASSERT_TRUE(frame->unpack(reinterpret_cast<uint8_t*>(pixels.data()), 6 * sizeof(uint16_t)));
    const std::vector<uint16_t> expected = {
            0x3ff, 0x001, 0x200, 0x007, 0xffff, 0xffff,  //
            0x040, 0x082, 0x0c1, 0x100, 0xffff, 0xffff,
    };
    EXPECT_EQ(pixels, expected);
}

TEST(RawFrameTest, RefusesLinesThatDontFit) {
    const ::android::base::unique_fd fd = makeBuffer(std::vector<uint8_t>(64));
    EXPECT_EQ(RawFrame::map(fd.get(), {8, 2}, 9), nullptr);
    EXPECT_EQ(RawFrame::map(fd.get(), {6, 2}, 16), nullptr);
}

}  // namespace gts6lwifi
