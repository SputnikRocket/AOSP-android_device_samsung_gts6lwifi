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
 * store lists all of its own: with no Venus device, the framework would
 * pick c2.v4l2.avc.decoder, which fails to start, before the software
 * decoder, and no video would play at all.
 *
 * The encoders' input buffers are also read by the CPU: the V4L2 encoders
 * convert RGB input, as SurfaceFlinger gives a screen recording, to NV12
 * on the CPU, but ask for input buffers for the video encoder alone, which
 * minigbm then won't map. The store adds CPU reads to the input usage they
 * ask for.
 *
 * The decoders don't know the surface's buffers that the framework gives to
 * AIDL services: see SurfaceBlockPool.
 */

#define LOG_TAG "android.hardware.media.c2-service.gts6lwifi"

#include <dlfcn.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <signal.h>
#include <sys/ioctl.h>

#include <list>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <C2Component.h>
#include <C2Config.h>
#include <C2PlatformSupport.h>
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

// CPU reads, as Codec2 has them: Android makes that gralloc's frequent CPU
// reads. Gralloc's own bits differ: its bit 1 is Codec2's protected memory.
constexpr uint64_t kUsageCpuRead = C2MemoryUsage::CPU_READ;

// Adds CPU reads to the input usage an encoder's interface reports
void AddCpuRead(C2Param* param) {
    if (param && param->index() == C2StreamUsageTuning::input::PARAM_TYPE) {
        static_cast<C2StreamUsageTuning::input*>(param)->value |= kUsageCpuRead;
    }
}

// An encoder's interface, reporting CPU reads in its input usage
class EncoderInterface : public C2ComponentInterface {
  public:
    explicit EncoderInterface(std::shared_ptr<C2ComponentInterface> intf)
        : intf_(std::move(intf)) {}

    C2String getName() const override { return intf_->getName(); }
    c2_node_id_t getId() const override { return intf_->getId(); }

    c2_status_t query_vb(const std::vector<C2Param*>& stackParams,
                         const std::vector<C2Param::Index>& heapParamIndices,
                         c2_blocking_t mayBlock,
                         std::vector<std::unique_ptr<C2Param>>* const heapParams) const override {
        const c2_status_t status =
                intf_->query_vb(stackParams, heapParamIndices, mayBlock, heapParams);
        for (C2Param* param : stackParams) {
            if (*param) AddCpuRead(param);
        }
        if (heapParams) {
            for (const auto& param : *heapParams) AddCpuRead(param.get());
        }
        return status;
    }

    c2_status_t config_vb(const std::vector<C2Param*>& params, c2_blocking_t mayBlock,
                          std::vector<std::unique_ptr<C2SettingResult>>* const failures) override {
        return intf_->config_vb(params, mayBlock, failures);
    }

    c2_status_t createTunnel_sm(c2_node_id_t targetComponent) override {
        return intf_->createTunnel_sm(targetComponent);
    }

    c2_status_t releaseTunnel_sm(c2_node_id_t targetComponent) override {
        return intf_->releaseTunnel_sm(targetComponent);
    }

    c2_status_t querySupportedParams_nb(
            std::vector<std::shared_ptr<C2ParamDescriptor>>* const params) const override {
        return intf_->querySupportedParams_nb(params);
    }

    c2_status_t querySupportedValues_vb(std::vector<C2FieldSupportedValuesQuery>& fields,
                                        c2_blocking_t mayBlock) const override {
        return intf_->querySupportedValues_vb(fields, mayBlock);
    }

  private:
    const std::shared_ptr<C2ComponentInterface> intf_;
};

// An encoder, with its interface wrapped as above
class Encoder : public C2Component {
  public:
    explicit Encoder(std::shared_ptr<C2Component> component)
        : component_(std::move(component)),
          intf_(std::make_shared<EncoderInterface>(component_->intf())) {}

    c2_status_t setListener_vb(const std::shared_ptr<Listener>& listener,
                               c2_blocking_t mayBlock) override {
        return component_->setListener_vb(listener, mayBlock);
    }

    c2_status_t queue_nb(std::list<std::unique_ptr<C2Work>>* const items) override {
        return component_->queue_nb(items);
    }

    c2_status_t announce_nb(const std::vector<C2WorkOutline>& items) override {
        return component_->announce_nb(items);
    }

    c2_status_t flush_sm(flush_mode_t mode,
                         std::list<std::unique_ptr<C2Work>>* const flushedWork) override {
        return component_->flush_sm(mode, flushedWork);
    }

    c2_status_t drain_nb(drain_mode_t mode) override { return component_->drain_nb(mode); }
    c2_status_t start() override { return component_->start(); }
    c2_status_t stop() override { return component_->stop(); }
    c2_status_t reset() override { return component_->reset(); }
    c2_status_t release() override { return component_->release(); }
    std::shared_ptr<C2ComponentInterface> intf() override { return intf_; }

  private:
    const std::shared_ptr<C2Component> component_;
    const std::shared_ptr<C2ComponentInterface> intf_;
};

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
            if (encoder) encoders_.insert(traits->name);
            traits_.push_back(traits);
        }
    }

    C2String getName() const override { return store_->getName(); }

    c2_status_t createComponent(C2String name,
                                std::shared_ptr<C2Component>* const component) override {
        if (!names_.count(name)) return C2_NOT_FOUND;
        const c2_status_t status = store_->createComponent(name, component);
        if (status == C2_OK && *component && encoders_.count(name)) {
            *component = std::make_shared<Encoder>(std::move(*component));
        }
        return status;
    }

    c2_status_t createInterface(C2String name,
                                std::shared_ptr<C2ComponentInterface>* const interface) override {
        if (!names_.count(name)) return C2_NOT_FOUND;
        const c2_status_t status = store_->createInterface(name, interface);
        if (status == C2_OK && *interface && encoders_.count(name)) {
            *interface = std::make_shared<EncoderInterface>(std::move(*interface));
        }
        return status;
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
    std::set<C2String> encoders_;
    std::vector<std::shared_ptr<const C2Component::Traits>> traits_;
};

// A block pool with a surface's buffers, which come through the framework's
// IGraphicBufferAllocator (IGBA) for AIDL services. The V4L2 decoders tell
// their buffers apart by the pool's allocator, and stop with an error at this
// one, which they don't know. Its buffers are told apart as BufferQueue's
// are, by their dma-buf, which each has first in its handle: say it is that.
class SurfaceBlockPool : public C2BlockPool {
  public:
    explicit SurfaceBlockPool(std::shared_ptr<C2BlockPool> pool) : pool_(std::move(pool)) {}

    local_id_t getLocalId() const override { return pool_->getLocalId(); }

    C2Allocator::id_t getAllocatorId() const override {
        return android::C2PlatformAllocatorStore::BUFFERQUEUE;
    }

    c2_status_t fetchGraphicBlock(uint32_t width, uint32_t height, uint32_t format,
                                  C2MemoryUsage usage,
                                  std::shared_ptr<C2GraphicBlock>* block) override {
        return pool_->fetchGraphicBlock(width, height, format, usage, block);
    }

    c2_status_t fetchGraphicBlock(uint32_t width, uint32_t height, uint32_t format,
                                  C2MemoryUsage usage, std::shared_ptr<C2GraphicBlock>* block,
                                  C2Fence* fence) override {
        return pool_->fetchGraphicBlock(width, height, format, usage, block, fence);
    }

  private:
    const std::shared_ptr<C2BlockPool> pool_;
};

}  // namespace

namespace android {

// The components get their block pools from this function of libcodec2_vndk.
// The dynamic linker looks in the executable first, so they call this one
// instead: it calls the library's, and wraps the pools above.
__attribute__((visibility("default"))) c2_status_t
GetCodec2BlockPool(C2BlockPool::local_id_t id, std::shared_ptr<const C2Component> component,
                   std::shared_ptr<C2BlockPool>* pool) {
    static const auto next = []() -> decltype(&GetCodec2BlockPool) {
        // By its own symbol's name, which is the library's as well
        Dl_info info;
        if (!dladdr(reinterpret_cast<void*>(&GetCodec2BlockPool), &info) || !info.dli_sname) {
            return nullptr;
        }
        return reinterpret_cast<decltype(&GetCodec2BlockPool)>(dlsym(RTLD_NEXT, info.dli_sname));
    }();
    if (!next) {
        LOG(ERROR) << "Cannot find libcodec2_vndk's GetCodec2BlockPool()";
        return C2_CORRUPTED;
    }

    const c2_status_t status = next(id, std::move(component), pool);
    if (status == C2_OK && *pool && (*pool)->getAllocatorId() == C2PlatformAllocatorStore::IGBA) {
        *pool = std::make_shared<SurfaceBlockPool>(std::move(*pool));
    }
    return status;
}

}  // namespace android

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
