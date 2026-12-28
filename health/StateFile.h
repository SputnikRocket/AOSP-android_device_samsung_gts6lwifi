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

#include <string>

namespace aidl::android::hardware::health::gts6lwifi {

// Replaces the file at |path| with |content|, so that a power cut leaves
// either the old content or the new one. False, with errno set, if it can't.
bool WriteStateFile(const std::string& path, const std::string& content);

}  // namespace aidl::android::hardware::health::gts6lwifi
