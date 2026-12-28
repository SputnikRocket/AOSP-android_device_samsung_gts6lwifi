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

#include <CameraMetadata.h>

#include <optional>

#include "GpuProcessor.h"

namespace gts6lwifi {

using ::android::hardware::camera::common::helper::CameraMetadata;

// The tone curve that a request asks for in place of libcamera's, or nullopt for
// the default one
std::optional<ToneCurve> toneCurveOf(const CameraMetadata& settings);

}  // namespace gts6lwifi
