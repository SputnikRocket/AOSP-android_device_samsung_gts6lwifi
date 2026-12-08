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

/*
 * Codec2's component store for the hardware video codecs: the V4L2 component
 * store of external/v4l2_codec2, over the kernel's Venus driver (stateful
 * V4L2 decoders and encoders), served as the AIDL IComponentStore
 * "default". v4l2_codec2's own service serves it over HIDL, which the
 * framework no longer takes from devices at this one's compatibility level
 * (202504). As AOSP's sample service (frameworks/av, media/codec2/hal/
 * services/vendor.cpp).
 */

#define LOG_TAG "android.hardware.media.c2-service.gts6lwifi"

#include <signal.h>

#include <memory>
#include <string>

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <codec2/aidl/ComponentStore.h>
#include <minijail.h>
#include <v4l2_codec2/v4l2/V4L2ComponentStore.h>

namespace {

constexpr char kBaseSeccompPolicyPath[] =
        "/vendor/etc/seccomp_policy/android.hardware.media.c2-default-seccomp_policy";
constexpr char kExtSeccompPolicyPath[] =
        "/vendor/etc/seccomp_policy/android.hardware.media.c2-extended-seccomp_policy";

constexpr uint32_t kThreadCount = 8;

}  // namespace

int main() {
    using ::aidl::android::hardware::media::c2::IComponentStore;
    using ::aidl::android::hardware::media::c2::utils::ComponentStore;

    android::base::InitLogging(nullptr, android::base::LogdLogger());

    signal(SIGPIPE, SIG_IGN);
    android::SetUpMinijail(kBaseSeccompPolicyPath, kExtSeccompPolicyPath);

    ABinderProcess_setThreadPoolMaxThreadCount(kThreadCount);
    ABinderProcess_startThreadPool();

    std::shared_ptr<C2ComponentStore> v4l2Store = android::V4L2ComponentStore::Create();
    if (!v4l2Store) {
        LOG(ERROR) << "Cannot create the V4L2 component store";
        return 1;
    }

    std::shared_ptr<IComponentStore> store = ndk::SharedRefBase::make<ComponentStore>(v4l2Store);
    const std::string instance = std::string(IComponentStore::descriptor) + "/default";
    if (AServiceManager_addService(store->asBinder().get(), instance.c_str()) != EX_NONE) {
        LOG(ERROR) << "Cannot register " << instance;
        return 1;
    }
    LOG(INFO) << "Registered " << instance;

    ABinderProcess_joinThreadPool();
    return 1;
}
