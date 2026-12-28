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

#define LOG_TAG "android.hardware.media.c2-service.gts6lwifi"
#define ATRACE_TAG ATRACE_TAG_VIDEO

#include "Encoder.h"

#include <C2AllocatorGralloc.h>
#include <C2Config.h>
#include <C2PlatformSupport.h>
#include <android-base/logging.h>
#include <pthread.h>
#include <sys/stat.h>
#include <utils/Trace.h>
#include <vndk/hardware_buffer.h>

#include <algorithm>
#include <map>
#include <utility>

#include "GpuConverter.h"

namespace gts6lwifi {

namespace {

// CPU reads, as Codec2 has them: Android makes that gralloc's frequent CPU
// reads. Gralloc's own bits differ: its bit 1 is Codec2's protected memory.
constexpr uint64_t kUsageCpuRead = C2MemoryUsage::CPU_READ;

void addCpuRead(C2Param* param) {
    if (param && param->index() == C2StreamUsageTuning::input::PARAM_TYPE) {
        static_cast<C2StreamUsageTuning::input*>(param)->value |= kUsageCpuRead;
    }
}

struct HardwareBufferDeleter {
    void operator()(AHardwareBuffer* buffer) const { AHardwareBuffer_release(buffer); }
};
using HardwareBuffer = std::unique_ptr<AHardwareBuffer, HardwareBufferDeleter>;

HardwareBuffer toHardwareBuffer(const C2Handle* handle) {
    AHardwareBuffer_Desc desc = {};
    desc.layers = 1;
    if (!android::ExtractMetadataFromCodec2GrallocHandle(handle, &desc.width, &desc.height,
                                                         &desc.format, &desc.usage, &desc.stride)) {
        return nullptr;
    }
    native_handle_t* gralloc = android::UnwrapNativeCodec2GrallocHandle(handle);
    if (gralloc == nullptr) return nullptr;
    AHardwareBuffer* buffer = nullptr;
    const int status = AHardwareBuffer_createFromHandle(
            &desc, gralloc, AHARDWAREBUFFER_CREATE_FROM_HANDLE_METHOD_CLONE, &buffer);
    native_handle_delete(gralloc);
    if (status != 0) LOG(ERROR) << "Cannot import a picture: " << status;
    return HardwareBuffer(status == 0 ? buffer : nullptr);
}

// Those that are RGB, or may be: the format of a surface's pictures is the
// implementation's choice
bool maybeRgb(uint32_t format) {
    return format == AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM ||
           format == AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM ||
           format == AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM ||
           format == AHARDWAREBUFFER_FORMAT_R10G10B10A2_UNORM ||
           format == AHARDWAREBUFFER_FORMAT_IMPLEMENTATION_DEFINED;
}

std::optional<C2ConstGraphicBlock> rgbPicture(const C2Work& work) {
    if (work.input.buffers.empty() || !work.input.buffers.front()) return std::nullopt;
    const C2BufferData data = work.input.buffers.front()->data();
    if (data.type() != C2BufferData::GRAPHIC) return std::nullopt;
    const std::vector<C2ConstGraphicBlock> blocks = data.graphicBlocks();
    if (blocks.size() != 1 ||
        !maybeRgb(android::ExtractFormatFromCodec2GrallocHandle(blocks.front().handle()))) {
        return std::nullopt;
    }
    return blocks.front();
}

// Fills in what an RGB picture's colours leave open: sRGB, in limited range,
// with the matrix that Android takes for a video of this size that doesn't say
// (ColorUtils::setDefaultCodecColorAspectsIfNeeded()). Also replaces a matrix
// that the converter doesn't have.
void setDefaults(C2StreamColorAspectsInfo::input* aspects, uint32_t width, uint32_t height) {
    if (aspects->range != C2Color::RANGE_FULL) aspects->range = C2Color::RANGE_LIMITED;
    if (aspects->primaries == C2Color::PRIMARIES_UNSPECIFIED) {
        aspects->primaries = C2Color::PRIMARIES_BT709;
    }
    if (aspects->transfer == C2Color::TRANSFER_UNSPECIFIED) {
        aspects->transfer = C2Color::TRANSFER_SRGB;
    }
    switch (aspects->matrix) {
        case C2Color::MATRIX_BT601:
        case C2Color::MATRIX_BT709:
        case C2Color::MATRIX_BT2020:
            break;
        default: {
            const bool standardDefinition =
                    (width <= 720 && height <= 576) || (width <= 576 && height <= 720);
            aspects->matrix = standardDefinition ? C2Color::MATRIX_BT601 : C2Color::MATRIX_BT709;
        }
    }
}

GpuConverter::Colors toColors(const C2StreamColorAspectsInfo::input& aspects) {
    GpuConverter::Colors colors = {.matrix = GpuConverter::Matrix::kBt709,
                                   .fullRange = aspects.range == C2Color::RANGE_FULL};
    if (aspects.matrix == C2Color::MATRIX_BT601) colors.matrix = GpuConverter::Matrix::kBt601;
    if (aspects.matrix == C2Color::MATRIX_BT2020) colors.matrix = GpuConverter::Matrix::kBt2020;
    return colors;
}

// Gralloc's choice is RGB for what the GPU draws, but NV12 for a camera's
// pictures, which the video encoder takes as they are
bool isNv12(const C2ConstGraphicBlock& block) {
    if (android::ExtractFormatFromCodec2GrallocHandle(block.handle()) !=
        AHARDWAREBUFFER_FORMAT_IMPLEMENTATION_DEFINED) {
        return false;
    }
    const C2GraphicView view = block.map().get();
    return view.error() == C2_OK && view.layout().type == C2PlanarLayout::TYPE_YUV;
}

}  // namespace

EncoderInterface::EncoderInterface(std::shared_ptr<C2ComponentInterface> intf)
    : mIntf(std::move(intf)) {}

c2_status_t EncoderInterface::query_vb(
        const std::vector<C2Param*>& stackParams,
        const std::vector<C2Param::Index>& heapParamIndices, c2_blocking_t mayBlock,
        std::vector<std::unique_ptr<C2Param>>* const heapParams) const {
    const c2_status_t status = mIntf->query_vb(stackParams, heapParamIndices, mayBlock, heapParams);
    for (C2Param* param : stackParams) {
        if (*param) addCpuRead(param);
    }
    if (heapParams) {
        for (const auto& param : *heapParams) addCpuRead(param.get());
    }
    return status;
}

// The conversion, on the thread
class Encoder::Converter {
  public:
    Converter(std::shared_ptr<State> state, std::shared_ptr<C2ComponentInterface> intf)
        : mState(std::move(state)), mIntf(std::move(intf)) {}

    // Whether it converts, once the first picture has shown it: the component
    // takes the format of its first picture for all
    std::optional<bool> converts() const { return mConverts; }

    // Replaces a work's picture with a YUV one if it is RGB, for which one has
    // to be free. Returns false if the component can't be given it.
    bool convert(C2Work* work) {
        applyConfigUpdate(*work);
        if (mConverts == false) return true;
        const std::optional<C2ConstGraphicBlock> rgb = rgbPicture(*work);
        if (!rgb) return true;
        if (!mConverts && isNv12(*rgb)) {
            mConverts = false;
            return true;
        }
        const bool converted = convertPicture(work, *rgb);
        // The CPU's conversion only knows eight bits per sample
        if (mConverts || android::ExtractFormatFromCodec2GrallocHandle(rgb->handle()) ==
                                 AHARDWAREBUFFER_FORMAT_R10G10B10A2_UNORM) {
            if (converted) mConverts = true;
            return converted;
        }
        LOG(INFO) << (converted ? "The GPU converts" : "Leaving to the CPU")
                  << " this encoder's RGB pictures";
        mConverts = converted;
        // The CPU only converts to BT.601 in limited range
        if (!converted) {
            mAspects.range = C2Color::RANGE_LIMITED;
            mAspects.matrix = C2Color::MATRIX_BT601;
            configure({&mAspects});
        }
        return true;
    }

  private:
    static constexpr c2_nsecs_t kTimeoutNs = 1'000'000'000;
    static constexpr size_t kMaxSources = 8;

    struct Picture {
        std::shared_ptr<C2GraphicBlock> block;
        std::unique_ptr<GpuConverter::YuvPicture> yuv;
    };

    void configure(const std::vector<C2Param*>& params) {
        std::vector<std::unique_ptr<C2SettingResult>> failures;
        const c2_status_t status = mIntf->config_vb(params, C2_MAY_BLOCK, &failures);
        // Not all that is offered exists in the component
        if (status != C2_OK && status != C2_BAD_INDEX) {
            LOG(WARNING) << "Cannot configure the encoder: " << status;
        }
    }

    // What changes with this work's picture, such as the colours of an input
    // surface. v4l2_codec2 takes no notice of it.
    void applyConfigUpdate(const C2Work& work) {
        if (work.input.configUpdate.empty()) return;
        std::vector<C2Param*> params;
        for (const auto& param : work.input.configUpdate) params.push_back(param.get());
        configure(params);
        mAspectsKnown = false;
    }

    // Tells the component what the converted pictures' colours are, for the
    // stream to say so
    void updateAspects(uint32_t width, uint32_t height) {
        if (mAspectsKnown) return;
        if (mIntf->query_vb({&mAspects}, {}, C2_MAY_BLOCK, nullptr) != C2_OK) {
            mAspects = C2StreamColorAspectsInfo::input(0u);
        }
        setDefaults(&mAspects, width, height);
        configure({&mAspects});
        mAspectsKnown = true;
    }

    bool convertPicture(C2Work* work, const C2ConstGraphicBlock& rgb) {
        ATRACE_NAME("Convert to YUV");
        updateAspects(rgb.width(), rgb.height());
        if (!mGpu) mGpu = GpuConverter::create();
        if (!mGpu) return false;

        const GpuConverter::RgbPicture* source = import(rgb);
        if (source == nullptr || rgb.fence().wait(kTimeoutNs) != C2_OK) return false;

        size_t index = 0;
        {
            std::lock_guard<std::mutex> lock(mState->lock);
            while (index < kPictures && mState->taken[index]) index++;
        }
        if (index == kPictures) return false;
        Picture& picture = mPictures[index];
        if ((!picture.block && !allocate(rgb.width(), rgb.height(), &picture)) ||
            !mGpu->convert(*source, *picture.yuv, toColors(mAspects))) {
            return false;
        }

        // Free again when the component lets go of it
        std::shared_ptr<C2Buffer> buffer = C2Buffer::CreateGraphicBuffer(
                picture.block->share(C2Rect(rgb.width(), rgb.height()), C2Fence()));
        {
            std::lock_guard<std::mutex> lock(mState->lock);
            mState->taken[index] = true;
        }
        C2Buffer* const raw = buffer.get();
        work->input.buffers.front() = std::shared_ptr<C2Buffer>(
                raw, [buffer = std::move(buffer), state = mState, index](C2Buffer*) mutable {
                    buffer.reset();
                    std::lock_guard<std::mutex> lock(state->lock);
                    state->taken[index] = false;
                    state->changed.notify_all();
                });
        return true;
    }

    // A surface uses a few buffers in turn: tell them by their dma-buf, whose
    // number isn't used again
    const GpuConverter::RgbPicture* import(const C2ConstGraphicBlock& block) {
        struct stat info;
        const C2Handle* handle = block.handle();
        if (handle == nullptr || handle->numFds < 1 || fstat(handle->data[0], &info) != 0) {
            return nullptr;
        }
        const auto found = mSources.find(info.st_ino);
        if (found != mSources.end()) return found->second.get();

        const HardwareBuffer buffer = toHardwareBuffer(handle);
        if (!buffer) return nullptr;
        std::unique_ptr<GpuConverter::RgbPicture> source = mGpu->importRgb(buffer.get());
        if (!source) return nullptr;
        if (mSources.size() >= kMaxSources) mSources.clear();
        return (mSources[info.st_ino] = std::move(source)).get();
    }

    // What the component takes: P010 for a stream with ten bits per sample
    uint32_t yuvFormat() const {
        C2StreamProfileLevelInfo::output profile(0u);
        const c2_status_t status = mIntf->query_vb({&profile}, {}, C2_MAY_BLOCK, nullptr);
        return status == C2_OK && profile.profile == C2Config::PROFILE_HEVC_MAIN_10
                       ? AHARDWAREBUFFER_FORMAT_YCbCr_P010
                       : AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420;
    }

    // As v4l2_codec2's own converter does, but for the CPU only to read, for
    // the layout: those that it may write are locked for each picture
    bool allocate(uint32_t width, uint32_t height, Picture* picture) {
        std::shared_ptr<C2BlockPool> pool;
        std::shared_ptr<C2GraphicBlock> block;
        c2_status_t status =
                android::GetCodec2BlockPool(C2BlockPool::BASIC_GRAPHIC, nullptr, &pool);
        if (status == C2_OK) {
            status = pool->fetchGraphicBlock(
                    width, height, yuvFormat(),
                    {C2MemoryUsage::CPU_READ, AHARDWAREBUFFER_USAGE_VIDEO_ENCODE}, &block);
        }
        if (status != C2_OK) {
            LOG(ERROR) << "Cannot allocate a picture for the encoder: " << status;
            return false;
        }
        const HardwareBuffer buffer = toHardwareBuffer(block->handle());
        if (!buffer) return false;
        picture->yuv = mGpu->importYuv(buffer.get());
        if (!picture->yuv) return false;
        picture->block = std::move(block);
        return true;
    }

    const std::shared_ptr<State> mState;
    const std::shared_ptr<C2ComponentInterface> mIntf;
    std::optional<bool> mConverts;
    C2StreamColorAspectsInfo::input mAspects{0u};
    bool mAspectsKnown = false;
    std::unique_ptr<GpuConverter> mGpu;  // outlives the pictures
    std::map<ino_t, std::unique_ptr<GpuConverter::RgbPicture>> mSources;
    std::array<Picture, kPictures> mPictures;
};

Encoder::Encoder(std::shared_ptr<C2Component> component)
    : mComponent(std::move(component)),
      mIntf(std::make_shared<EncoderInterface>(mComponent->intf())) {}

Encoder::~Encoder() {
    stopThread();
}

c2_status_t Encoder::setListener_vb(const std::shared_ptr<Listener>& listener,
                                    c2_blocking_t mayBlock) {
    const c2_status_t status = mComponent->setListener_vb(listener, mayBlock);
    if (status == C2_OK) {
        std::lock_guard<std::mutex> lock(mState->lock);
        mState->listener = listener;
    }
    return status;
}

// Returns false if there is no thread: the component then says what is wrong
bool Encoder::enqueue(std::deque<Item>&& items) {
    std::lock_guard<std::mutex> lock(mState->lock);
    if (!mState->running) return false;
    for (Item& item : items) mState->items.push_back(std::move(item));
    mState->changed.notify_all();
    return true;
}

c2_status_t Encoder::queue_nb(std::list<std::unique_ptr<C2Work>>* const items) {
    std::deque<Item> queued;
    for (auto& work : *items) queued.push_back({.work = std::move(work), .drain = {}});
    if (enqueue(std::move(queued))) {
        items->clear();
        return C2_OK;
    }
    std::list<std::unique_ptr<C2Work>> refused;
    for (Item& item : queued) refused.push_back(std::move(item.work));
    items->swap(refused);
    return mComponent->queue_nb(items);
}

c2_status_t Encoder::drain_nb(drain_mode_t mode) {
    std::deque<Item> queued;
    queued.push_back({.work = nullptr, .drain = mode});
    return enqueue(std::move(queued)) ? C2_OK : mComponent->drain_nb(mode);
}

// What the thread hasn't started with
std::deque<Encoder::Item> Encoder::takeItems() {
    std::deque<Item> items;
    std::lock_guard<std::mutex> lock(mState->lock);
    items.swap(mState->items);
    return items;
}

c2_status_t Encoder::flush_sm(flush_mode_t mode,
                              std::list<std::unique_ptr<C2Work>>* const flushedWork) {
    for (Item& item : takeItems()) {
        if (!item.work) continue;
        item.work->input.buffers.clear();
        if (flushedWork) flushedWork->push_back(std::move(item.work));
    }
    {
        // What it has started with goes to the component, which flushes it next.
        // It may be busy with another one right after.
        std::unique_lock<std::mutex> lock(mState->lock);
        const uint64_t passed = mState->passed;
        mState->changed.wait(lock, [&] { return !mState->busy || mState->passed != passed; });
    }
    return mComponent->flush_sm(mode, flushedWork);
}

c2_status_t Encoder::start() {
    const c2_status_t status = mComponent->start();
    if (status != C2_OK) return status;
    {
        std::lock_guard<std::mutex> lock(mState->lock);
        mState->running = true;
    }
    mThread = std::thread(&Encoder::run, this);
    return C2_OK;
}

c2_status_t Encoder::stop() {
    stopThread();
    return mComponent->stop();
}

c2_status_t Encoder::reset() {
    stopThread();
    return mComponent->reset();
}

c2_status_t Encoder::release() {
    stopThread();
    return mComponent->release();
}

void Encoder::stopThread() {
    {
        std::lock_guard<std::mutex> lock(mState->lock);
        mState->running = false;
        mState->changed.notify_all();
    }
    if (mThread.joinable()) mThread.join();
    takeItems();
}

c2_status_t Encoder::pass(Item item, Converter* converter) {
    if (item.drain) return mComponent->drain_nb(*item.drain);
    if (item.work && !converter->convert(item.work.get())) return C2_CORRUPTED;
    std::list<std::unique_ptr<C2Work>> items;
    items.push_back(std::move(item.work));
    return mComponent->queue_nb(&items);
}

void Encoder::run() {
    pthread_setname_np(pthread_self(), "EncoderInput");
    Converter converter(mState, mIntf);

    std::unique_lock<std::mutex> lock(mState->lock);
    while (true) {
        mState->changed.wait(lock, [&] {
            if (!mState->running) return true;
            if (mState->items.empty()) return false;
            const auto& taken = mState->taken;
            return converter.converts() == false ||
                   std::find(taken.begin(), taken.end(), false) != taken.end();
        });
        if (!mState->running) break;
        Item item = std::move(mState->items.front());
        mState->items.pop_front();
        mState->busy = true;
        lock.unlock();

        const c2_status_t status = pass(std::move(item), &converter);

        lock.lock();
        mState->busy = false;
        mState->passed++;
        mState->changed.notify_all();
        if (status != C2_OK) {
            LOG(ERROR) << "Cannot pass on what was queued: " << status;
            const std::shared_ptr<Listener> listener = mState->listener;
            lock.unlock();
            if (listener) listener->onError_nb(mComponent, status);
            lock.lock();
        }
    }
}

}  // namespace gts6lwifi
