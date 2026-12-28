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

#define LOG_TAG "CameraHal"

#include "FaceDetector.h"

#include <android-base/file.h>
#include <android-base/logging.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

extern "C" {
#include <DCR.h>
#include <FaceFinder.h>
#include <SDK.h>
}

namespace gts6lwifi {

namespace {

// In pixels: a face of about a tenth of the picture's width, and one that
// fills it
constexpr uint32_t kMinEyeDistance = 10;
constexpr uint32_t kMaxEyeDistance = FaceDetector::kMaxPictureLength / 2;
constexpr float kMinScore = 0.5f;

// Turns a picture clockwise by quarters
void turn(std::span<const uint8_t> picture, Size size, int quarters,
          std::vector<uint8_t>* result) {
    result->resize(picture.size());
    auto out = result->begin();
    const Size turned = quarters % 2 == 0 ? size : Size{size.height, size.width};
    for (int32_t y = 0; y < turned.height; y++) {
        for (int32_t x = 0; x < turned.width; x++) {
            int32_t fromX = x;
            int32_t fromY = y;
            if (quarters == 1) {
                fromX = y;
                fromY = size.height - 1 - x;
            } else if (quarters == 2) {
                fromX = size.width - 1 - x;
                fromY = size.height - 1 - y;
            } else if (quarters == 3) {
                fromX = size.width - 1 - y;
                fromY = x;
            }
            *out++ = picture[static_cast<size_t>(fromY) * size.width + fromX];
        }
    }
}

// Where a part of a picture turned by turn() was before
Rect turnBack(const Rect& rect, Size size, int quarters) {
    const auto width = static_cast<float>(size.width);
    const auto height = static_cast<float>(size.height);
    switch (quarters) {
        case 1:
            return {rect.top, height - rect.left - rect.width, rect.height, rect.width};
        case 2:
            return {width - rect.left - rect.width, height - rect.top - rect.height, rect.width,
                    rect.height};
        case 3:
            return {width - rect.top - rect.height, rect.left, rect.height, rect.width};
        default:
            return rect;
    }
}

Point toPoint(const btk_Node& node) {
    return {static_cast<float>(node.x) / (1 << 16), static_cast<float>(node.y) / (1 << 16)};
}

}  // namespace

std::unique_ptr<FaceDetector> FaceDetector::create(const std::string& data) {
    std::string content;
    if (!::android::base::ReadFileToString(data, &content)) {
        PLOG(ERROR) << "Cannot read " << data;
        return nullptr;
    }

    std::unique_ptr<FaceDetector> detector(new FaceDetector);
    btk_SDKCreateParam sdkParameters = btk_SDK_defaultParam();
    sdkParameters.fpMalloc = malloc;
    sdkParameters.fpFree = free;
    sdkParameters.maxImageWidth = kMaxPictureLength;
    sdkParameters.maxImageHeight = kMaxPictureLength;
    const btk_DCRCreateParam imageParameters = btk_DCR_defaultParam();
    btk_FaceFinderCreateParam finderParameters = btk_FaceFinder_defaultParam();
    finderParameters.pModuleParam = content.data();
    finderParameters.moduleParamSize = content.size();
    finderParameters.maxDetectableFaces = kMaxFaces;
    if (btk_SDK_create(&sdkParameters, &detector->mSdk) != btk_STATUS_OK ||
        btk_DCR_create(detector->mSdk, &imageParameters, &detector->mImage) != btk_STATUS_OK ||
        btk_FaceFinder_create(detector->mSdk, &finderParameters, &detector->mFinder) !=
                btk_STATUS_OK ||
        btk_FaceFinder_setRange(detector->mFinder, kMinEyeDistance, kMaxEyeDistance) !=
                btk_STATUS_OK) {
        LOG(ERROR) << "Cannot set the face detector up";
        return nullptr;
    }
    return detector;
}

FaceDetector::~FaceDetector() {
    if (mFinder != nullptr) btk_FaceFinder_close(mFinder);
    if (mImage != nullptr) btk_DCR_close(mImage);
    if (mSdk != nullptr) btk_SDK_close(mSdk);
}

std::vector<Face> FaceDetector::detect(std::span<const uint8_t> luma, Size size) {
    if (size.width > kMaxPictureLength || size.height > kMaxPictureLength ||
        luma.size() < static_cast<size_t>(size.width) * size.height) {
        return {};
    }
    const uint8_t* picture = luma.data();
    Size turned = size;
    if (mSide != 0) {
        turn(luma.first(static_cast<size_t>(size.width) * size.height), size, mSide, &mTurned);
        picture = mTurned.data();
        if (mSide % 2 != 0) std::swap(turned.width, turned.height);
    }

    std::vector<Face> faces;
    if (btk_DCR_assignGrayByteImage(mImage, picture, turned.width, turned.height) ==
                btk_STATUS_OK &&
        btk_FaceFinder_putDCR(mFinder, mImage) == btk_STATUS_OK) {
        const uint32_t count = btk_FaceFinder_faces(mFinder);
        for (uint32_t i = 0; i < count; i++) {
            btk_Node left;
            btk_Node right;
            if (btk_FaceFinder_getDCR(mFinder, mImage) != btk_STATUS_OK ||
                btk_DCR_getNode(mImage, 0, &left) != btk_STATUS_OK ||
                btk_DCR_getNode(mImage, 1, &right) != btk_STATUS_OK) {
                break;
            }
            const float score = static_cast<float>(btk_DCR_confidence(mImage)) / (1 << 24);
            if (score < kMinScore) continue;
            // It only finds the eyes
            const Point leftEye = toPoint(left);
            const Point rightEye = toPoint(right);
            const float distance = std::hypot(rightEye.x - leftEye.x, rightEye.y - leftEye.y);
            const Rect bounds = {(leftEye.x + rightEye.x) / 2 - 1.1f * distance,
                                 (leftEye.y + rightEye.y) / 2 - 0.8f * distance, 2.2f * distance,
                                 2.6f * distance};
            const Rect whole = {0, 0, static_cast<float>(size.width),
                                static_cast<float>(size.height)};
            faces.push_back({intersect(turnBack(bounds, size, mSide), whole),
                             std::min(score, 1.0f)});
        }
    }
    std::stable_sort(faces.begin(), faces.end(),
                     [](const Face& a, const Face& b) { return a.score > b.score; });
    if (faces.empty()) mSide = (mSide + 1) % kSides;
    return faces;
}

}  // namespace gts6lwifi
