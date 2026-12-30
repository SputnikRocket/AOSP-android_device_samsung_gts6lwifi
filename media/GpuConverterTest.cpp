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

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <random>
#include <vector>

#include "GpuConverter.h"

namespace gts6lwifi {
namespace {

struct Size {
    uint32_t width;
    uint32_t height;
};

struct Case {
    Size size;
    GpuConverter::Colors colors;
    bool tenBits;
};

struct HardwareBufferDeleter {
    void operator()(AHardwareBuffer* buffer) const { AHardwareBuffer_release(buffer); }
};
using HardwareBuffer = std::unique_ptr<AHardwareBuffer, HardwareBufferDeleter>;

HardwareBuffer allocate(Size size, uint32_t format, uint64_t usage) {
    const AHardwareBuffer_Desc desc = {
            .width = size.width,
            .height = size.height,
            .layers = 1,
            .format = format,
            .usage = usage,
            .stride = 0,
            .rfu0 = 0,
            .rfu1 = 0,
    };
    AHardwareBuffer* buffer = nullptr;
    return HardwareBuffer(AHardwareBuffer_allocate(&desc, &buffer) == 0 ? buffer : nullptr);
}

HardwareBuffer allocateRgb(Size size) {
    return allocate(
            size, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
            AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE);
}

// As the service's: AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420 is NV12 for the encoder
HardwareBuffer allocateYuv(Size size, bool tenBits) {
    return allocate(
            size, tenBits ? AHARDWAREBUFFER_FORMAT_YCbCr_P010 : AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420,
            AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_VIDEO_ENCODE);
}

// Three primaries and their mixes from left to right, darker to the bottom,
// with noise in the lower half
std::vector<uint8_t> makePicture(Size size) {
    std::mt19937 random(1);
    std::vector<uint8_t> rgba(size_t{size.width} * size.height * 4);
    for (uint32_t y = 0; y < size.height; y++) {
        for (uint32_t x = 0; x < size.width; x++) {
            uint8_t* pixel = &rgba[(size_t{y} * size.width + x) * 4];
            const uint32_t bar = x * 8 / size.width;
            const uint8_t level = static_cast<uint8_t>(255 - y * 255 / size.height);
            for (int channel = 0; channel < 3; channel++) {
                pixel[channel] = y >= size.height / 2        ? static_cast<uint8_t>(random())
                                 : (bar >> channel & 1) != 0 ? level
                                                             : 0;
            }
            pixel[3] = static_cast<uint8_t>(random());  // which must not matter
        }
    }
    return rgba;
}

void write(AHardwareBuffer* buffer, Size size, const std::vector<uint8_t>& rgba) {
    AHardwareBuffer_Desc desc = {};
    AHardwareBuffer_describe(buffer, &desc);
    void* data = nullptr;
    ASSERT_EQ(
            AHardwareBuffer_lock(buffer, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1, nullptr, &data),
            0);
    for (uint32_t y = 0; y < size.height; y++) {
        std::copy_n(&rgba[size_t{y} * size.width * 4], size_t{size.width} * 4,
                    static_cast<uint8_t*>(data) + size_t{y} * desc.stride * 4);
    }
    ASSERT_EQ(AHardwareBuffer_unlock(buffer, nullptr), 0);
}

struct Yuv {
    double y, u, v;
};

double chromaRange(const Case& test) {
    if (test.colors.fullRange) return test.tenBits ? 1023 : 255;
    return test.tenBits ? 224 * 4 : 224;
}

// By the standards' formulas, from RGB from 0 to 255
Yuv toYuv(const double (&rgb)[3], const Case& test) {
    double red = 0.2126, blue = 0.0722;
    if (test.colors.matrix == GpuConverter::Matrix::kBt601) red = 0.299, blue = 0.114;
    if (test.colors.matrix == GpuConverter::Matrix::kBt2020) red = 0.2627, blue = 0.0593;
    const double steps = test.tenBits ? 4 : 1;
    const double maximum = test.tenBits ? 1023 : 255;
    const double lumaRange = test.colors.fullRange ? maximum : 219 * steps;
    const double r = rgb[0] / 255, g = rgb[1] / 255, b = rgb[2] / 255;
    const double y = red * r + (1 - red - blue) * g + blue * b;
    return {
            .y = y * lumaRange + (test.colors.fullRange ? 0 : 16 * steps),
            .u = std::min((b - y) / (1 - blue) / 2 * chromaRange(test) + 128 * steps, maximum),
            .v = std::min((r - y) / (1 - red) / 2 * chromaRange(test) + 128 * steps, maximum),
    };
}

// The largest difference between the buffer and the formula, for all three
void compare(AHardwareBuffer* buffer, const Case& test, const std::vector<uint8_t>& rgba) {
    const Size size = test.size;
    AHardwareBuffer_Planes planes = {};
    ASSERT_EQ(AHardwareBuffer_lockPlanes(buffer, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, nullptr,
                                         &planes),
              0);
    const auto value = [&](int plane, uint32_t x, uint32_t y) {
        const AHardwareBuffer_Plane& p = planes.planes[plane];
        const uint8_t* sample =
                static_cast<const uint8_t*>(p.data) + size_t{y} * p.rowStride + x * p.pixelStride;
        return test.tenBits ? *reinterpret_cast<const uint16_t*>(sample) / 64.0 : *sample;
    };
    const auto pixel = [&](uint32_t x, uint32_t y, int channel) {
        return static_cast<double>(rgba[(size_t{y} * size.width + x) * 4 + channel]);
    };
    double luma = 0, blue = 0, red = 0;
    for (uint32_t y = 0; y < size.height; y++) {
        for (uint32_t x = 0; x < size.width; x++) {
            const double rgb[] = {pixel(x, y, 0), pixel(x, y, 1), pixel(x, y, 2)};
            luma = std::max(luma, std::abs(value(0, x, y) - toYuv(rgb, test).y));
        }
    }
    for (uint32_t y = 0; y < size.height / 2; y++) {
        for (uint32_t x = 0; x < size.width / 2; x++) {
            double mean[3];
            for (int channel = 0; channel < 3; channel++) {
                mean[channel] =
                        (pixel(2 * x, 2 * y, channel) + pixel(2 * x + 1, 2 * y, channel) +
                         pixel(2 * x, 2 * y + 1, channel) + pixel(2 * x + 1, 2 * y + 1, channel)) /
                        4;
            }
            const Yuv expected = toYuv(mean, test);
            blue = std::max(blue, std::abs(value(1, x, y) - expected.u));
            red = std::max(red, std::abs(value(2, x, y) - expected.v));
        }
    }
    EXPECT_EQ(AHardwareBuffer_unlock(buffer, nullptr), 0);
    // Half a step for the rounding. The texture filter's weights have eight
    // bits: one that is off by the last of them in both directions moves the
    // average by 1/256 of the difference between two opposite pixels, which is
    // up to the whole range in the noise.
    EXPECT_LE(luma, 0.6);
    const double tolerance = 0.5 + chromaRange(test) / 256;
    EXPECT_LE(blue, tolerance);
    EXPECT_LE(red, tolerance);
}

class GpuConverterTest : public testing::TestWithParam<Case> {};

TEST_P(GpuConverterTest, Converts) {
    const Case test = GetParam();
    const Size size = test.size;
    const std::unique_ptr<GpuConverter> converter = GpuConverter::create();
    ASSERT_NE(converter, nullptr);
    const HardwareBuffer rgb = allocateRgb(size);
    const HardwareBuffer yuv = allocateYuv(size, test.tenBits);
    ASSERT_NE(rgb, nullptr);
    ASSERT_NE(yuv, nullptr);
    const std::vector<uint8_t> rgba = makePicture(size);
    ASSERT_NO_FATAL_FAILURE(write(rgb.get(), size, rgba));

    const auto source = converter->importRgb(rgb.get());
    const auto target = converter->importYuv(yuv.get());
    ASSERT_NE(source, nullptr);
    ASSERT_NE(target, nullptr);
    ASSERT_TRUE(converter->convert(*source, *target, test.colors));
    compare(yuv.get(), test, rgba);

    constexpr int kTimes = 60;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kTimes; i++) {
        ASSERT_TRUE(converter->convert(*source, *target, test.colors));
    }
    const std::chrono::duration<double, std::milli> time = std::chrono::steady_clock::now() - start;
    std::cout << size.width << "x" << size.height << ": " << time.count() / kTimes
              << " ms for a picture\n";
}

constexpr GpuConverter::Colors kBt601 = {GpuConverter::Matrix::kBt601, false};
constexpr GpuConverter::Colors kBt709 = {GpuConverter::Matrix::kBt709, false};
constexpr GpuConverter::Colors kBt709Full = {GpuConverter::Matrix::kBt709, true};
constexpr GpuConverter::Colors kBt2020 = {GpuConverter::Matrix::kBt2020, false};

INSTANTIATE_TEST_SUITE_P(Cases, GpuConverterTest,
                         testing::Values(Case{{640, 480}, kBt601, false},
                                         Case{{1280, 800}, kBt709, false},
                                         Case{{1920, 1080}, kBt709Full, false},
                                         Case{{2560, 1600}, kBt709Full, false},
                                         Case{{1920, 1080}, kBt2020, true},
                                         Case{{3840, 2160}, kBt2020, true}));

TEST(GpuConverterErrorTest, RefusesOtherBuffers) {
    const std::unique_ptr<GpuConverter> converter = GpuConverter::create();
    ASSERT_NE(converter, nullptr);
    const Size size = {640, 480};
    const HardwareBuffer rgb = allocateRgb(size);
    ASSERT_NE(rgb, nullptr);
    EXPECT_EQ(converter->importYuv(rgb.get()), nullptr);

    const HardwareBuffer larger = allocateYuv({1280, 800}, false);
    ASSERT_NE(larger, nullptr);
    const auto source = converter->importRgb(rgb.get());
    const auto target = converter->importYuv(larger.get());
    ASSERT_NE(source, nullptr);
    ASSERT_NE(target, nullptr);
    EXPECT_FALSE(converter->convert(*source, *target, kBt709));
}

}  // namespace
}  // namespace gts6lwifi
