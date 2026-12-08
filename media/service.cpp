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
 *
 * The store lists only the components that a V4L2 device can run. The V4L2
 * store lists all of its own: in X9, with no Venus device, the framework
 * picked c2.v4l2.avc.decoder, which failed to start, before the software
 * decoder, and no video played at all.
 */

#define LOG_TAG "android.hardware.media.c2-service.gts6lwifi"

#include <fcntl.h>
#include <linux/videodev2.h>
#include <signal.h>
#include <sys/ioctl.h>

#include <memory>
#include <set>
#include <string>
#include <vector>

#include <C2Component.h>
#include <android-base/logging.h>
#include <android-base/stringprintf.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>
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

// The compressed formats the V4L2 memory-to-memory devices take, on the
// OUTPUT queue for decoders or give, on the CAPTURE queue for encoders,
// looked for where v4l2_codec2 looks (/dev/video0 to 9)
std::set<uint32_t> CodedFormats(v4l2_buf_type type) {
    std::set<uint32_t> formats;
    for (int i = 0; i < 10; i++) {
        const std::string path = android::base::StringPrintf("/dev/video%d", i);
        android::base::unique_fd fd(open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC));
        if (fd < 0) continue;
        v4l2_fmtdesc desc = {};
        desc.type = type;
        for (; ioctl(fd.get(), VIDIOC_ENUM_FMT, &desc) == 0; desc.index++)
            formats.insert(desc.pixelformat);
    }
    return formats;
}

uint32_t CodedFormat(const std::string& mediaType) {
    if (mediaType == "video/avc") return V4L2_PIX_FMT_H264;
    if (mediaType == "video/hevc") return V4L2_PIX_FMT_HEVC;
    if (mediaType == "video/x-vnd.on2.vp8") return V4L2_PIX_FMT_VP8;
    if (mediaType == "video/x-vnd.on2.vp9") return V4L2_PIX_FMT_VP9;
    return 0;
}

// A component store with the components of another that a device can run,
// as found when made: v4l2_codec2 looks its devices up once too. Secure
// decoders are left out: they need secure buffers, which nothing here
// allocates.
class DeviceComponentStore : public C2ComponentStore {
  public:
    explicit DeviceComponentStore(std::shared_ptr<C2ComponentStore> store)
        : store_(std::move(store)) {
        const std::set<uint32_t> decodes = CodedFormats(V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE);
        const std::set<uint32_t> encodes = CodedFormats(V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
        for (const auto& traits : store_->listComponents()) {
            const bool encoder = traits->kind == C2Component::KIND_ENCODER;
            const bool secure = android::base::EndsWith(traits->name, ".secure");
            if (secure || !(encoder ? encodes : decodes).count(CodedFormat(traits->mediaType))) {
                LOG(INFO) << "Not listing " << traits->name
                          << (secure ? ": no secure buffers" : ": no device runs it");
                continue;
            }
            LOG(INFO) << "Listing " << traits->name;
            names_.insert(traits->name);
            traits_.push_back(traits);
        }
    }

    C2String getName() const override { return store_->getName(); }

    c2_status_t createComponent(C2String name,
                                std::shared_ptr<C2Component>* const component) override {
        if (!names_.count(name)) return C2_NOT_FOUND;
        return store_->createComponent(name, component);
    }

    c2_status_t createInterface(C2String name,
                                std::shared_ptr<C2ComponentInterface>* const interface) override {
        if (!names_.count(name)) return C2_NOT_FOUND;
        return store_->createInterface(name, interface);
    }

    std::vector<std::shared_ptr<const C2Component::Traits>> listComponents() override {
        return traits_;
    }

    c2_status_t copyBuffer(std::shared_ptr<C2GraphicBuffer> src,
                           std::shared_ptr<C2GraphicBuffer> dst) override {
        return store_->copyBuffer(std::move(src), std::move(dst));
    }

    c2_status_t query_sm(const std::vector<C2Param*>& stackParams,
                         const std::vector<C2Param::Index>& heapParamIndices,
                         std::vector<std::unique_ptr<C2Param>>* const heapParams) const override {
        return store_->query_sm(stackParams, heapParamIndices, heapParams);
    }

    c2_status_t config_sm(const std::vector<C2Param*>& params,
                          std::vector<std::unique_ptr<C2SettingResult>>* const failures) override {
        return store_->config_sm(params, failures);
    }

    std::shared_ptr<C2ParamReflector> getParamReflector() const override {
        return store_->getParamReflector();
    }

    c2_status_t querySupportedParams_nb(
            std::vector<std::shared_ptr<C2ParamDescriptor>>* const params) const override {
        return store_->querySupportedParams_nb(params);
    }

    c2_status_t querySupportedValues_sm(
            std::vector<C2FieldSupportedValuesQuery>& fields) const override {
        return store_->querySupportedValues_sm(fields);
    }

  private:
    const std::shared_ptr<C2ComponentStore> store_;
    std::set<C2String> names_;
    std::vector<std::shared_ptr<const C2Component::Traits>> traits_;
};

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

    std::shared_ptr<IComponentStore> store = ndk::SharedRefBase::make<ComponentStore>(
            std::make_shared<DeviceComponentStore>(std::move(v4l2Store)));
    const std::string instance = std::string(IComponentStore::descriptor) + "/default";
    if (AServiceManager_addService(store->asBinder().get(), instance.c_str()) != EX_NONE) {
        LOG(ERROR) << "Cannot register " << instance;
        return 1;
    }
    LOG(INFO) << "Registered " << instance;

    ABinderProcess_joinThreadPool();
    return 1;
}
