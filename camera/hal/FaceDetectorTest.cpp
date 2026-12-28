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

#include "FaceDetector.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

namespace gts6lwifi {

namespace {

constexpr Size kPicture = {320, 240};

struct Ellipse {
    Point middle;  // in the face, whose eyes are at -1 and 1
    float width;
    float height;
    float brightness;
};

// What a face looks like to the detector: bright skin with dark eyes, brows,
// nostrils and a mouth
constexpr Ellipse kFeatures[] = {
        {{0, 1}, 4.2f, 5.6f, 190},          // skin
        {{-1, -0.55f}, 1.1f, 0.25f, 90},    // brows
        {{1, -0.55f}, 1.1f, 0.25f, 90},     //
        {{-1, 0}, 0.9f, 0.45f, 60},         // eyes
        {{1, 0}, 0.9f, 0.45f, 60},          //
        {{0, 0.7f}, 0.35f, 1.2f, 215},      // nose
        {{-0.25f, 1.35f}, 0.25f, 0.2f, 90},  // nostrils
        {{0.25f, 1.35f}, 0.25f, 0.2f, 90},   //
        {{0, 2.2f}, 1.5f, 0.4f, 100},       // mouth
};

// A face around a point, with an eye distance, turned by quarters
std::vector<uint8_t> drawFace(Point middle, float eyeDistance, int quarters) {
    std::vector<uint8_t> picture;
    for (int y = 0; y < kPicture.height; y++) {
        for (int x = 0; x < kPicture.width; x++) {
            Point point = {(static_cast<float>(x) - middle.x) / (eyeDistance / 2),
                           (static_cast<float>(y) - middle.y) / (eyeDistance / 2)};
            for (int i = 0; i < quarters; i++) point = {point.y, -point.x};
            float brightness = 110;
            for (const Ellipse& feature : kFeatures) {
                const float distance =
                        std::hypot((point.x - feature.middle.x) / (feature.width / 2),
                                   (point.y - feature.middle.y) / (feature.height / 2));
                // Soft edges
                const float part = std::clamp((1.2f - distance) / 0.4f, 0.0f, 1.0f);
                brightness = std::lerp(brightness, feature.brightness, part);
            }
            picture.push_back(static_cast<uint8_t>(brightness));
        }
    }
    return picture;
}

}  // namespace

class FaceDetectorTest : public testing::Test {
  protected:
    void SetUp() override {
        mDetector = FaceDetector::create();
        ASSERT_NE(mDetector, nullptr);
    }

    // Looks at a picture from all sides
    std::vector<Face> detect(const std::vector<uint8_t>& picture) {
        std::vector<Face> faces;
        for (int i = 0; i < FaceDetector::kSides && faces.empty(); i++) {
            faces = mDetector->detect(picture, kPicture);
        }
        return faces;
    }

    std::unique_ptr<FaceDetector> mDetector;
};

TEST_F(FaceDetectorTest, FindsFacesFromAllSides) {
    for (int quarters = 0; quarters < 4; quarters++) {
        const Point eyes = {200, 110};
        const std::vector<Face> faces = detect(drawFace(eyes, 30, quarters));
        ASSERT_EQ(faces.size(), 1u) << quarters;
        const Rect& bounds = faces[0].bounds;
        // The eyes are in the middle of the face's upper part
        EXPECT_LT(bounds.left, eyes.x);
        EXPECT_LT(bounds.top, eyes.y);
        EXPECT_GT(bounds.left + bounds.width, eyes.x);
        EXPECT_GT(bounds.top + bounds.height, eyes.y);
        const bool upright = quarters % 2 == 0;
        EXPECT_NEAR(upright ? bounds.width : bounds.height, 66, 20) << quarters;
        const Point middle = {bounds.left + bounds.width / 2, bounds.top + bounds.height / 2};
        const Point toChin = quarters == 0   ? Point{0, 1}
                             : quarters == 1 ? Point{-1, 0}
                             : quarters == 2 ? Point{0, -1}
                                             : Point{1, 0};
        EXPECT_NEAR(middle.x, eyes.x + 15 * toChin.x, 10) << quarters;
        EXPECT_NEAR(middle.y, eyes.y + 15 * toChin.y, 10) << quarters;
    }
}

TEST_F(FaceDetectorTest, FindsNoneInAnEmptyPicture) {
    EXPECT_TRUE(detect(std::vector<uint8_t>(320 * 240, 128)).empty());
    EXPECT_TRUE(mDetector->detect({}, kPicture).empty());
    EXPECT_TRUE(mDetector->detect(std::vector<uint8_t>(640 * 480), {640, 480}).empty());
}

}  // namespace gts6lwifi
