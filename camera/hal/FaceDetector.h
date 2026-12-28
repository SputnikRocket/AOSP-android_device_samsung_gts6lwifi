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
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "Geometry.h"

struct btk_DCR;
struct btk_FaceFinder;
struct btk_SDK;

namespace gts6lwifi {

struct Face {
    Rect bounds;      // from the brows to the chin, in the picture's pixels
    float score = 0;  // from 0 to 1
};

/*
 * Finds faces in small grey pictures, with AOSP's own detector (external/neven),
 * which android.media.FaceDetector has, too. Not thread safe.
 *
 * It only knows upright faces, and the tablet can be held in any way: as long
 * as there is no face, each picture is looked at from another side.
 */
class FaceDetector {
  public:
    static constexpr int32_t kMaxPictureLength = 320;
    static constexpr int kMaxFaces = 8;
    // Pictures after which all sides had their turn
    static constexpr int kSides = 4;

    // Returns nullptr if its data can't be read
    static std::unique_ptr<FaceDetector> create(
            const std::string& data = "/vendor/etc/camera/RFFspeed_501.bmd");
    ~FaceDetector();

    // The lines have no padding, and are at most kMaxPictureLength long, as are
    // the columns. The best face comes first.
    std::vector<Face> detect(std::span<const uint8_t> luma, Size size);

  private:
    FaceDetector() = default;

    btk_SDK* mSdk = nullptr;
    btk_DCR* mImage = nullptr;
    btk_FaceFinder* mFinder = nullptr;
    int mSide = 0;  // the quarter turns, clockwise, that make faces upright
    std::vector<uint8_t> mTurned;
};

}  // namespace gts6lwifi
