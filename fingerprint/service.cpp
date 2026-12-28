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

#define LOG_TAG "gts6lwifi-fingerprint"

#include <cstdlib>
#include <memory>
#include <optional>
#include <string>

#include <aidl/android/hardware/security/secureclock/ISecureClock.h>
#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "Fingerprint.h"
#include "TokenKey.h"

namespace {

using ::aidl::android::hardware::security::secureclock::ISecureClock;
using ::aidl::android::hardware::security::secureclock::TimeStampToken;

constexpr char kSavedCalibration[] = "/data/vendor/fingerprint/calibration";
// On stock's sec_efs partition
constexpr char kFactoryCalibration[] =
        "/mnt/vendor/sec_efs/biometrics/meta/egis_calibration_data.bin";
constexpr char kBacklight[] = "/sys/class/backlight/ae94000.dsi.0";
constexpr char kBatteryTemperature[] = "/sys/class/power_supply/sm5705-fuel-gauge/temp";

std::optional<int32_t> batteryTemperature() {
    std::string text;
    int32_t temperature;
    if (!android::base::ReadFileToString(kBatteryTemperature, &text) ||
        !android::base::ParseInt(android::base::Trim(text), &temperature)) {
        return std::nullopt;
    }
    return temperature;
}

// The application for keys signs all tokens, and has the clock for them
std::optional<int64_t> tokenTime() {
    static const std::string instance = std::string(ISecureClock::descriptor) + "/default";
    const auto clock =
            ISecureClock::fromBinder(ndk::SpAIBinder(AServiceManager_checkService(instance.c_str())));
    TimeStampToken token;
    if (!clock || !clock->generateTimeStamp(0, &token).isOk()) {
        LOG(ERROR) << "the secure clock doesn't answer";
        return std::nullopt;
    }
    return token.timestamp.milliSeconds;
}

std::string userDirectory(int32_t userId) {
    return "/data/vendor_de/" + std::to_string(userId) + "/fpdata";
}

}  // namespace

int main(int, char* argv[]) {
    android::base::InitLogging(argv);

    std::unique_ptr<gts6lwifi::Sensor> sensor = gts6lwifi::GpioSensor::open();
    if (!sensor) return EXIT_FAILURE;

    const auto finger = std::make_shared<gts6lwifi::Finger>();
    const auto light = std::make_shared<gts6lwifi::BacklightLight>(kBacklight);
    const std::shared_ptr<gts6lwifi::Hardware> hardware(new gts6lwifi::Hardware{
            .finger = finger,
            .light = light,
            .tokenTime = tokenTime,
            .matcher = gts6lwifi::Matcher({
                    .app = gts6lwifi::dualfp::Dualfp::create(),
                    .fetchTokenKey = [] { return gts6lwifi::TokenKey::create().fetch(); },
                    .sensor = std::move(sensor),
                    .light = light,
                    .finger = finger,
                    .batteryTemperature = batteryTemperature,
                    .calibration = {kSavedCalibration, kFactoryCalibration},
            }),
            .worker = {},
    });
    // Takes a moment, which the first session needn't wait for
    hardware->worker.post([matcher = &hardware->matcher] { matcher->prepare(); });

    ABinderProcess_setThreadPoolMaxThreadCount(0);
    const auto service =
            ndk::SharedRefBase::make<gts6lwifi::Fingerprint>(hardware, userDirectory);
    const std::string instance = std::string(gts6lwifi::Fingerprint::descriptor) + "/default";
    CHECK_EQ(AServiceManager_addService(service->asBinder().get(), instance.c_str()), STATUS_OK)
            << "can't register " << instance;
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // it never returns
}
