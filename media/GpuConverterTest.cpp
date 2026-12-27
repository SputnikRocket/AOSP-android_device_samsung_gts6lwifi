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

#include "GpuConverter.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <random>
#include <vector>

namespace gts6lwifi {
namespace {

struct Size {
    uint32_t width;
    uint32_t height;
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
HardwareBuffer allocateNv12(Size size) {
    return allocate(size, AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420,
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

struct Formula {
    double luma[3];
    double blue[3];
    double red[3];
};

// BT.601 as libyuv has it, for up to 720x576
constexpr Formula kBt601 = {
        {66 / 256.0, 129 / 256.0, 25 / 256.0},
        {-38 / 256.0, -74 / 256.0, 112 / 256.0},
        {112 / 256.0, -94 / 256.0, -18 / 256.0},
};

// BT.709 from its weights of red and blue, for what is larger
constexpr Formula makeBt709() {
    constexpr double kRed = 0.2126, kBlue = 0.0722, kGreen = 1 - kRed - kBlue;
    constexpr double kLuma = 219 / 255.0, kChroma = 224 / 255.0 / 2;
    return {
            {kLuma * kRed, kLuma * kGreen, kLuma * kBlue},
            {-kChroma * kRed / (1 - kBlue), -kChroma * kGreen / (1 - kBlue), kChroma},
            {kChroma, -kChroma * kGreen / (1 - kRed), -kChroma * kBlue / (1 - kRed)},
    };
}

double apply(const double (&weights)[3], const double (&rgb)[3]) {
    return weights[0] * rgb[0] + weights[1] * rgb[1] + weights[2] * rgb[2];
}

// The largest difference between the buffer and the formula, for all three
void compare(AHardwareBuffer* buffer, Size size, const std::vector<uint8_t>& rgba) {
    AHardwareBuffer_Planes planes = {};
    ASSERT_EQ(AHardwareBuffer_lockPlanes(buffer, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, nullptr,
                                         &planes),
              0);
    const auto value = [&](int plane, uint32_t x, uint32_t y) {
        const AHardwareBuffer_Plane& p = planes.planes[plane];
        return static_cast<const uint8_t*>(p.data)[size_t{y} * p.rowStride + x * p.pixelStride];
    };
    const auto pixel = [&](uint32_t x, uint32_t y, int channel) {
        return static_cast<double>(rgba[(size_t{y} * size.width + x) * 4 + channel]);
    };
    const Formula formula = size.height <= 576 ? kBt601 : makeBt709();
    double luma = 0, blue = 0, red = 0;
    for (uint32_t y = 0; y < size.height; y++) {
        for (uint32_t x = 0; x < size.width; x++) {
            const double rgb[] = {pixel(x, y, 0), pixel(x, y, 1), pixel(x, y, 2)};
            const double expected = apply(formula.luma, rgb) + 16;
            luma = std::max(luma, std::abs(value(0, x, y) - expected));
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
            const double u = apply(formula.blue, mean) + 128;
            const double v = apply(formula.red, mean) + 128;
            blue = std::max(blue, std::abs(value(1, x, y) - u));
            red = std::max(red, std::abs(value(2, x, y) - v));
        }
    }
    EXPECT_EQ(AHardwareBuffer_unlock(buffer, nullptr), 0);
    // Half a step for the rounding. The texture filter, whose weights have
    // eight bits, adds the most between the noise's pixels.
    EXPECT_LE(luma, 0.6);
    EXPECT_LE(blue, 1.25);
    EXPECT_LE(red, 1.25);
}

class GpuConverterTest : public testing::TestWithParam<Size> {};

TEST_P(GpuConverterTest, Converts) {
    const Size size = GetParam();
    const std::unique_ptr<GpuConverter> converter = GpuConverter::create();
    ASSERT_NE(converter, nullptr);
    const HardwareBuffer rgb = allocateRgb(size);
    const HardwareBuffer nv12 = allocateNv12(size);
    ASSERT_NE(rgb, nullptr);
    ASSERT_NE(nv12, nullptr);
    const std::vector<uint8_t> rgba = makePicture(size);
    ASSERT_NO_FATAL_FAILURE(write(rgb.get(), size, rgba));

    const auto source = converter->importRgb(rgb.get());
    const auto target = converter->importNv12(nv12.get());
    ASSERT_NE(source, nullptr);
    ASSERT_NE(target, nullptr);
    ASSERT_TRUE(converter->convert(*source, *target));
    compare(nv12.get(), size, rgba);

    constexpr int kTimes = 60;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kTimes; i++) ASSERT_TRUE(converter->convert(*source, *target));
    const std::chrono::duration<double, std::milli> time = std::chrono::steady_clock::now() - start;
    std::cout << size.width << "x" << size.height << ": " << time.count() / kTimes
              << " ms for a picture\n";
}

INSTANTIATE_TEST_SUITE_P(Sizes, GpuConverterTest,
                         testing::Values(Size{640, 480}, Size{1280, 800}, Size{1920, 1080},
                                         Size{2560, 1600}));

TEST(GpuConverterErrorTest, RefusesOtherBuffers) {
    const std::unique_ptr<GpuConverter> converter = GpuConverter::create();
    ASSERT_NE(converter, nullptr);
    const Size size = {640, 480};
    const HardwareBuffer rgb = allocateRgb(size);
    ASSERT_NE(rgb, nullptr);
    EXPECT_EQ(converter->importNv12(rgb.get()), nullptr);

    const HardwareBuffer larger = allocateNv12({1280, 800});
    ASSERT_NE(larger, nullptr);
    const auto source = converter->importRgb(rgb.get());
    const auto target = converter->importNv12(larger.get());
    ASSERT_NE(source, nullptr);
    ASSERT_NE(target, nullptr);
    EXPECT_FALSE(converter->convert(*source, *target));
}

}  // namespace
}  // namespace gts6lwifi
