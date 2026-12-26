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

#include <memory>
#include <string>
#include <vector>

#include <aidl/android/hardware/gnss/BnAGnss.h>
#include <aidl/android/hardware/gnss/BnAGnssRil.h>
#include <aidl/android/hardware/gnss/BnGnssAntennaInfo.h>
#include <aidl/android/hardware/gnss/BnGnssConfiguration.h>
#include <aidl/android/hardware/gnss/BnGnssPowerIndication.h>
#include <aidl/android/hardware/gnss/IGnss.h>
#include <aidl/android/hardware/gnss/visibility_control/BnGnssVisibilityControl.h>

/*
 * The extensions that every GNSS HAL has to have, but that have nothing to do
 * here: this tablet has no mobile network, so no assistance over it (SUPL),
 * no emergency calls and no one else than Android to give positions to; and
 * the HAL claims none of the optional capabilities that the others are for.
 */
namespace gts6lwifi::gnss {

namespace aidl_gnss = aidl::android::hardware::gnss;

class AGnss : public aidl_gnss::BnAGnss {
  public:
    ndk::ScopedAStatus setCallback(const std::shared_ptr<aidl_gnss::IAGnssCallback>&) override {
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus dataConnClosed() override { return ndk::ScopedAStatus::ok(); }
    ndk::ScopedAStatus dataConnFailed() override { return ndk::ScopedAStatus::ok(); }
    ndk::ScopedAStatus setServer(aidl_gnss::IAGnssCallback::AGnssType, const std::string&,
                                 int32_t) override {
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus dataConnOpen(int64_t, const std::string&, ApnIpType) override {
        return ndk::ScopedAStatus::ok();
    }
};

class AGnssRil : public aidl_gnss::BnAGnssRil {
  public:
    ndk::ScopedAStatus setCallback(const std::shared_ptr<aidl_gnss::IAGnssRilCallback>&) override {
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus setRefLocation(const AGnssRefLocation&) override {
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus setSetId(SetIdType, const std::string&) override {
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus updateNetworkState(const NetworkAttributes&) override {
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus injectNiSuplMessageData(const std::vector<uint8_t>&, int32_t) override {
        return ndk::ScopedAStatus::fromServiceSpecificError(aidl_gnss::IGnss::ERROR_GENERIC);
    }
};

class GnssAntennaInfo : public aidl_gnss::BnGnssAntennaInfo {
  public:
    ndk::ScopedAStatus setCallback(
            const std::shared_ptr<aidl_gnss::IGnssAntennaInfoCallback>&) override {
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus close() override { return ndk::ScopedAStatus::ok(); }
};

class GnssConfiguration : public aidl_gnss::BnGnssConfiguration {
  public:
    ndk::ScopedAStatus setSuplVersion(int32_t) override { return ndk::ScopedAStatus::ok(); }
    ndk::ScopedAStatus setSuplMode(int32_t) override { return ndk::ScopedAStatus::ok(); }
    ndk::ScopedAStatus setLppProfile(int32_t) override { return ndk::ScopedAStatus::ok(); }
    ndk::ScopedAStatus setGlonassPositioningProtocol(int32_t) override {
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus setEmergencySuplPdn(bool) override { return ndk::ScopedAStatus::ok(); }
    ndk::ScopedAStatus setEsExtensionSec(int32_t) override { return ndk::ScopedAStatus::ok(); }
    ndk::ScopedAStatus setBlocklist(const std::vector<aidl_gnss::BlocklistedSource>&) override {
        return ndk::ScopedAStatus::ok();
    }
};

class GnssPowerIndication : public aidl_gnss::BnGnssPowerIndication {
  public:
    ndk::ScopedAStatus setCallback(
            const std::shared_ptr<aidl_gnss::IGnssPowerIndicationCallback>& callback) override {
        // Nothing here measures the engine's power
        return callback ? callback->setCapabilitiesCb(0) : ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus requestGnssPowerStats() override { return ndk::ScopedAStatus::ok(); }
};

class GnssVisibilityControl : public aidl_gnss::visibility_control::BnGnssVisibilityControl {
  public:
    ndk::ScopedAStatus enableNfwLocationAccess(const std::vector<std::string>&) override {
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus setCallback(
            const std::shared_ptr<aidl_gnss::visibility_control::IGnssVisibilityControlCallback>&)
            override {
        return ndk::ScopedAStatus::ok();
    }
};

}  // namespace gts6lwifi::gnss
