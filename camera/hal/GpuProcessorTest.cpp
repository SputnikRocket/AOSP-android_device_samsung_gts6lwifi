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

// The GPU's scaling and colours, against their formula, and its time. It needs
// the tablet: run it there.

#include <android/hardware_buffer.h>
#include <gtest/gtest.h>
#include <vndk/hardware_buffer.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>

#include "GpuProcessor.h"
#include "GrallocBuffer.h"

namespace gts6lwifi {

namespace {

constexpr Size kFrame = {2088, 1184};
constexpr Size kPicture = {1920, 1080};
constexpr float kBlue = 0.5f;

using HardwareBuffer = std::unique_ptr<AHardwareBuffer, decltype(&AHardwareBuffer_release)>;

// Red rises from left to right, and green from top to bottom
HardwareBuffer makeFrame(size_t* stride) {
    AHardwareBuffer_Desc description = {};
    description.width = kFrame.width;
    description.height = kFrame.height;
    description.layers = 1;
    description.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    description.usage =
            AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
    AHardwareBuffer* allocated = nullptr;
    if (AHardwareBuffer_allocate(&description, &allocated) != 0) {
        return HardwareBuffer(nullptr, &AHardwareBuffer_release);
    }
    HardwareBuffer buffer(allocated, &AHardwareBuffer_release);
    AHardwareBuffer_describe(allocated, &description);
    *stride = size_t{description.stride} * 4;

    void* data = nullptr;
    if (AHardwareBuffer_lock(allocated, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1, nullptr,
                             &data) != 0) {
        return HardwareBuffer(nullptr, &AHardwareBuffer_release);
    }
    for (int y = 0; y < kFrame.height; y++) {
        uint8_t* pixel = static_cast<uint8_t*>(data) + static_cast<size_t>(y) * *stride;
        for (int x = 0; x < kFrame.width; x++, pixel += 4) {
            pixel[0] = static_cast<uint8_t>(x * 255 / (kFrame.width - 1));
            pixel[1] = static_cast<uint8_t>(y * 255 / (kFrame.height - 1));
            pixel[2] = static_cast<uint8_t>(std::lround(kBlue * 255));
            pixel[3] = 255;
        }
    }
    AHardwareBuffer_unlock(allocated, nullptr);
    return buffer;
}

}  // namespace

class GpuProcessorTest : public testing::Test {
  protected:
    void SetUp() override {
        mProcessor = GpuProcessor::create();
        ASSERT_NE(mProcessor, nullptr);

        size_t stride = 0;
        mFrameBuffer = makeFrame(&stride);
        ASSERT_NE(mFrameBuffer, nullptr);
        const native_handle_t* handle = AHardwareBuffer_getNativeHandle(mFrameBuffer.get());
        mFrame = mProcessor->importFrame(handle->data[0], kFrame, stride);
        ASSERT_NE(mFrame, nullptr);

        mPictureBuffer = GrallocBuffer::allocateNv12(kPicture);
        ASSERT_NE(mPictureBuffer, nullptr);
        mPicture = mPictureBuffer->picture(*mProcessor, kPicture);
        ASSERT_NE(mPicture, nullptr);
    }

    void TearDown() override {
        if (mPictureBuffer) mPictureBuffer->releasePicture();
        mFrame.reset();
        mProcessor.reset();
    }

    std::unique_ptr<GpuProcessor> mProcessor;
    HardwareBuffer mFrameBuffer{nullptr, &AHardwareBuffer_release};
    std::unique_ptr<GpuProcessor::Frame> mFrame;
    std::shared_ptr<GrallocBuffer> mPictureBuffer;
    GpuProcessor::Picture* mPicture = nullptr;
};

TEST_F(GpuProcessorTest, ScalesAndConverts) {
    GpuProcessor::Settings settings;
    settings.crop = cropToAspect({0, 0, kFrame.width, kFrame.height}, kPicture);
    ASSERT_TRUE(mProcessor->draw(*mFrame, *mPicture, settings));
    ASSERT_TRUE(mProcessor->finish());

    float worst = 0;
    ASSERT_TRUE(mPictureBuffer->readNv12(kPicture, [&](const Nv12View& view) {
        for (int y = 0; y < kPicture.height; y++) {
            for (int x = 0; x < kPicture.width; x++) {
                // The pixel's centre in the frame. The edges repeat.
                const auto position = [](float pixel, int size, float start, float length,
                                         int frameSize) {
                    const float centre = start + (pixel + 0.5f) * length / size - 0.5f;
                    return std::clamp(centre / static_cast<float>(frameSize - 1), 0.0f, 1.0f);
                };
                const float red = position(x, kPicture.width, settings.crop.left,
                                           settings.crop.width, kFrame.width);
                const float green = position(y, kPicture.height, settings.crop.top,
                                             settings.crop.height, kFrame.height);
                const float luma = 255 * (0.299f * red + 0.587f * green + 0.114f * kBlue);
                worst = std::max(worst, std::abs(luma - view.luma[y * view.lumaStride + x]));
            }
        }
    }));
    // The frame's 8 bits, and the picture's
    EXPECT_LE(worst, 2.0f);
}

TEST_F(GpuProcessorTest, FollowsAWarp) {
    // The frame turned by a half around its middle, and larger towards the bottom
    Warp warp;
    for (int row = 0; row <= Warp::kRows; row++) {
        for (int column = 0; column <= Warp::kColumns; column++) {
            const float y = static_cast<float>(row) / Warp::kRows;
            const float x = static_cast<float>(column) / Warp::kColumns;
            warp.at(column, row) = {(0.9f - 0.8f * x) * kFrame.width,
                                    (0.9f - 0.8f * y * y) * kFrame.height};
        }
    }
    GpuProcessor::Settings settings;
    settings.crop = {0, 0, 0.8f * kFrame.width, 0.8f * kFrame.height};
    settings.warp = &warp;
    ASSERT_TRUE(mProcessor->draw(*mFrame, *mPicture, settings));
    ASSERT_TRUE(mProcessor->finish());

    float worst = 0;
    ASSERT_TRUE(mPictureBuffer->readNv12(kPicture, [&](const Nv12View& view) {
        for (int y = 0; y < kPicture.height; y++) {
            for (int x = 0; x < kPicture.width; x++) {
                const float across = (static_cast<float>(x) + 0.5f) / kPicture.width;
                const float down = (static_cast<float>(y) + 0.5f) / kPicture.height;
                const float red = 0.9f - 0.8f * across;
                const float green = 0.9f - 0.8f * down * down;
                const float luma = 255 * (0.299f * red + 0.587f * green + 0.114f * kBlue);
                worst = std::max(worst, std::abs(luma - view.luma[y * view.lumaStride + x]));
            }
        }
    }));
    EXPECT_LE(worst, 2.5f);
}

TEST_F(GpuProcessorTest, AppliesTheToneCurve) {
    // Turns the brightness around, and gives the channels different ranges
    ToneCurve curve;
    for (size_t i = 0; i < curve.size(); i++) {
        const float value = static_cast<float>(i) / static_cast<float>(curve.size() - 1);
        curve[i] = {1 - value, 0.5f * value, 0.25f};
    }
    GpuProcessor::Settings settings;
    settings.crop = cropToAspect({0, 0, kFrame.width, kFrame.height}, kPicture);
    settings.toneCurve = &curve;
    ASSERT_TRUE(mProcessor->draw(*mFrame, *mPicture, settings));
    ASSERT_TRUE(mProcessor->finish());

    ASSERT_TRUE(mPictureBuffer->readNv12(kPicture, [&](const Nv12View& view) {
        // In the middle, where red and green are 0.5
        const uint8_t luma =
                view.luma[kPicture.height / 2 * view.lumaStride + kPicture.width / 2];
        EXPECT_NEAR(luma, 255 * (0.299f * 0.5f + 0.587f * 0.25f + 0.114f * 0.25f), 2);
    }));
}

TEST_F(GpuProcessorTest, TimePerPicture) {
    GpuProcessor::Settings settings;
    settings.crop = cropToAspect({0, 0, kFrame.width, kFrame.height}, kPicture);
    settings.noise = 0.02f;
    settings.sharpness = 0.4f;
    for (int radius = 0; radius <= 2; radius++) {
        settings.denoiseRadius = radius;
        constexpr int kPictures = 30;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < kPictures; i++) {
            ASSERT_TRUE(mProcessor->draw(*mFrame, *mPicture, settings));
            ASSERT_TRUE(mProcessor->finish());
        }
        const std::chrono::duration<double, std::milli> time =
                std::chrono::steady_clock::now() - start;
        std::cout << kPicture.width << "x" << kPicture.height << ", noise reduction over " << radius
                  << " pixels: " << time.count() / kPictures << " ms" << std::endl;
    }
}

}  // namespace gts6lwifi
