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

#include "StateFile.h"

#include <fcntl.h>
#include <unistd.h>

#include <cstdio>

#include <android-base/file.h>
#include <android-base/unique_fd.h>

namespace aidl::android::hardware::health::gts6lwifi {

using ::android::base::unique_fd;
using ::android::base::WriteStringToFd;

bool WriteStateFile(const std::string& path, const std::string& content) {
    const std::string temp = path + ".tmp";
    unique_fd fd(
            TEMP_FAILURE_RETRY(open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)));
    if (fd < 0) return false;

    if (!WriteStringToFd(content, fd) || fsync(fd)) return false;
    fd.reset();

    return rename(temp.c_str(), path.c_str()) == 0;
}

}  // namespace aidl::android::hardware::health::gts6lwifi
