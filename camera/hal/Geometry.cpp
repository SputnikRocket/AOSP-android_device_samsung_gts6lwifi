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

#include "Geometry.h"

#include <algorithm>

namespace gts6lwifi {

Rect cropToAspect(const Rect& rect, Size aspect) {
    const float ratio = static_cast<float>(aspect.width) / static_cast<float>(aspect.height);
    Rect crop = rect;
    if (rect.width > rect.height * ratio) {
        crop.width = rect.height * ratio;
        crop.left += (rect.width - crop.width) / 2;
    } else {
        crop.height = rect.width / ratio;
        crop.top += (rect.height - crop.height) / 2;
    }
    return crop;
}

Rect centerCropRegion(const Rect& requested, Size activeArray, float maxZoom) {
    const auto width = static_cast<float>(activeArray.width);
    const auto height = static_cast<float>(activeArray.height);
    Rect crop;
    crop.width = std::clamp(requested.width, width / maxZoom, width);
    crop.height = std::clamp(requested.height, height / maxZoom, height);
    crop.left = (width - crop.width) / 2;
    crop.top = (height - crop.height) / 2;
    return crop;
}

Rect activeArrayToFrame(const Rect& rect, Size activeArray, Size frame) {
    const float scale = static_cast<float>(frame.width) / static_cast<float>(activeArray.width);
    const float frameTop =
            (static_cast<float>(activeArray.height) - static_cast<float>(frame.height) / scale) / 2;
    const auto frameWidth = static_cast<float>(frame.width);
    const auto frameHeight = static_cast<float>(frame.height);
    Rect mapped;
    mapped.width = std::min(rect.width * scale, frameWidth);
    mapped.height = std::min(rect.height * scale, frameHeight);
    mapped.left = std::clamp(rect.left * scale, 0.0f, frameWidth - mapped.width);
    mapped.top = std::clamp((rect.top - frameTop) * scale, 0.0f, frameHeight - mapped.height);
    return mapped;
}

}  // namespace gts6lwifi
