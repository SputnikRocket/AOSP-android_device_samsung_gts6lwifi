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

#define LOG_TAG "CameraHal"

#include "CameraSession.h"

#include <Exif.h>
#include <aidl/android/hardware/camera/device/CameraBlob.h>
#include <aidl/android/hardware/camera/device/CameraBlobId.h>
#include <aidl/android/hardware/camera/device/CaptureResult.h>
#include <aidl/android/hardware/camera/device/ErrorMsg.h>
#include <aidl/android/hardware/camera/device/HalStream.h>
#include <aidl/android/hardware/camera/device/ShutterMsg.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <libcamera/control_ids.h>
#include <libcamera/formats.h>
#include <pthread.h>
#include <sync/sync.h>
#include <system/graphics.h>
#include <time.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <numeric>
#include <optional>
#include <span>
#include <string>

#include "Status.h"
#include "ToneCurve.h"

namespace gts6lwifi {

using ::aidl::android::hardware::camera::device::BufferCache;
using ::aidl::android::hardware::camera::device::BufferStatus;
using ::aidl::android::hardware::camera::device::CameraBlob;
using ::aidl::android::hardware::camera::device::CameraBlobId;
using ::aidl::android::hardware::camera::device::CameraOfflineSessionInfo;
using ::aidl::android::hardware::camera::device::CaptureResult;
using ::aidl::android::hardware::camera::device::ConfigureStreamsRet;
using ::aidl::android::hardware::camera::device::ErrorMsg;
using ::aidl::android::hardware::camera::device::HalStream;
using ::aidl::android::hardware::camera::device::ICameraOfflineSession;
using ::aidl::android::hardware::camera::device::NotifyMsg;
using ::aidl::android::hardware::camera::device::RequestTemplate;
using ::aidl::android::hardware::camera::device::ShutterMsg;
using ::aidl::android::hardware::graphics::common::BufferUsage;
using ::aidl::android::hardware::graphics::common::Dataspace;
using ::aidl::android::hardware::graphics::common::PixelFormat;
using ::android::hardware::camera::common::helper::ExifUtils;
using ndk::ScopedAStatus;

namespace {

using namespace std::chrono_literals;

// Many frames, even of the longest and with photos. Only a camera that stopped
// takes that, and the camera service closes it then.
constexpr auto kFrameTimeout = 5s;
constexpr int kFenceTimeoutMs = 1000;
// Without requests, the sensor and the camera subsystem would go on taking
// frames for nobody. Longer than the pauses that apps make between requests.
constexpr auto kIdleTimeout = 3s;
constexpr size_t kMetadataQueueSize = 256 * 1024;
// One to compress while the next is taken
constexpr size_t kMaxPhotoBuffers = 2;

// Exif's segment has to be below 64 KiB, with the thumbnail in it
constexpr size_t kMaxThumbnailBytes = 60 * 1024;

// The noise of a pixel at a gain of 1, as its standard deviation after the
// gamma curve, which makes it about the same for all brightnesses: a pixel of
// 1 um holds some 4500 electrons, of which it catches 67 more or less.
constexpr float kNoise = 0.007f;
constexpr float kFastSharpness = 0.4f;
constexpr float kHighQualitySharpness = 0.6f;

// Often enough for faces to be followed, on a part of one of the CPU's cores
constexpr int64_t kFaceIntervalNs = 150'000'000;

BufferUsage combine(std::initializer_list<BufferUsage> usages) {
    int64_t combined = 0;
    for (const BufferUsage usage : usages) combined |= static_cast<int64_t>(usage);
    return static_cast<BufferUsage>(combined);
}

bool has(BufferUsage usages, BufferUsage usage) {
    return (static_cast<int64_t>(usages) & static_cast<int64_t>(usage)) != 0;
}

// Whether the buffer can be written to. A fence that didn't signal stays, to
// go back with the buffer.
bool waitForFence(::android::base::unique_fd* fence) {
    if (!fence->ok()) return true;
    if (sync_wait(fence->get(), kFenceTimeoutMs) != 0) {
        PLOG(ERROR) << "A buffer isn't free";
        return false;
    }
    fence->reset();
    return true;
}

int64_t monotonicNs() {
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1'000'000'000LL + now.tv_nsec;
}

std::vector<uint8_t> makeExif(const CameraMetadata& metadata, Size size,
                              std::span<const uint8_t> thumbnail) {
    CameraMetadata settings = metadata;
    // ExifUtils only knows the automatic mode
    settings.erase(ANDROID_CONTROL_AWB_MODE);
    const camera_metadata_ro_entry awb = metadata.find(ANDROID_CONTROL_AWB_MODE);
    const bool manualWhiteBalance =
            awb.count > 0 && awb.data.u8[0] != ANDROID_CONTROL_AWB_MODE_AUTO;
    const camera_metadata_ro_entry sensitivity = metadata.find(ANDROID_SENSOR_SENSITIVITY);
    constexpr uint16_t kNoFlash = 0x20;

    const std::unique_ptr<ExifUtils> exif(ExifUtils::create());
    if (!exif->initialize() ||
        !exif->setFromMetadata(settings, static_cast<size_t>(size.width),
                               static_cast<size_t>(size.height)) ||
        !exif->setMake(::android::base::GetProperty("ro.product.vendor.manufacturer", "")) ||
        !exif->setModel(::android::base::GetProperty("ro.product.vendor.model", "")) ||
        !exif->setWhiteBalance(manualWhiteBalance ? 1 : 0) || !exif->setFlash(kNoFlash) ||
        (sensitivity.count > 0 &&
         !exif->setIsoSpeedRating(static_cast<uint16_t>(
                 std::clamp(sensitivity.data.i32[0], 0, static_cast<int32_t>(UINT16_MAX))))) ||
        !exif->generateApp1(thumbnail.data(), static_cast<uint32_t>(thumbnail.size()))) {
        LOG(ERROR) << "Cannot make a photo's Exif data";
        return {};
    }
    const uint8_t* const app1 = exif->getApp1Buffer();
    return std::vector<uint8_t>(app1, app1 + exif->getApp1Length());
}

uint8_t stabilizationMode(const CameraMetadata& settings) {
    const camera_metadata_ro_entry entry = settings.find(ANDROID_CONTROL_VIDEO_STABILIZATION_MODE);
    return entry.count > 0 ? entry.data.u8[0] : ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF;
}

bool wantsFaceRectangles(const CameraMetadata& settings) {
    const camera_metadata_ro_entry entry = settings.find(ANDROID_STATISTICS_FACE_DETECT_MODE);
    return entry.count > 0 && entry.data.u8[0] != ANDROID_STATISTICS_FACE_DETECT_MODE_OFF;
}

// Whether exposure and focus are to follow faces
bool hasFacePriority(const CameraMetadata& settings) {
    const camera_metadata_ro_entry mode = settings.find(ANDROID_CONTROL_MODE);
    const camera_metadata_ro_entry scene = settings.find(ANDROID_CONTROL_SCENE_MODE);
    return mode.count > 0 && mode.data.u8[0] == ANDROID_CONTROL_MODE_USE_SCENE_MODE &&
           scene.count > 0 && scene.data.u8[0] == ANDROID_CONTROL_SCENE_MODE_FACE_PRIORITY;
}

int jpegQuality(const CameraMetadata& metadata, uint32_t tag) {
    const camera_metadata_ro_entry entry = metadata.find(tag);
    return entry.count > 0 ? std::clamp<int>(entry.data.u8[0], 1, 100) : 95;
}

}  // namespace

std::shared_ptr<CameraSession> CameraSession::create(
        const CameraInfo& info, std::shared_ptr<libcamera::CameraManager> manager,
        std::shared_ptr<ICameraDeviceCallback> callback) {
    if (!manager) return nullptr;
    std::shared_ptr<libcamera::Camera> camera = manager->get(info.id());
    if (!camera) {
        LOG(ERROR) << info.id() << ": no such camera";
        return nullptr;
    }
    if (const int error = camera->acquire(); error != 0) {
        LOG(ERROR) << info.id() << ": cannot use the camera: " << strerror(-error);
        return nullptr;
    }

    auto session = ndk::SharedRefBase::make<CameraSession>(info, std::move(manager),
                                                           std::move(camera), std::move(callback));
    if (!session->initialize()) return nullptr;
    return session;
}

CameraSession::CameraSession(const CameraInfo& info,
                             std::shared_ptr<libcamera::CameraManager> manager,
                             std::shared_ptr<libcamera::Camera> camera,
                             std::shared_ptr<ICameraDeviceCallback> callback)
    : mInfo(info),
      mManager(std::move(manager)),
      mCamera(std::move(camera)),
      mCallback(std::move(callback)),
      mGyroscope(info.isFront(), info.orientation()) {
    mCamera->requestCompleted.connect(this, &CameraSession::onRequestCompleted);
}

CameraSession::~CameraSession() {
    // The camera service may have gone without closing it
    close();
    if (mIdleThread.joinable()) mIdleThread.join();
}

bool CameraSession::initialize() {
    mRequestQueue = std::make_unique<MetadataQueue>(kMetadataQueueSize, false /* not blocking */);
    mResultQueue = std::make_unique<MetadataQueue>(kMetadataQueueSize, false /* not blocking */);
    if (!mRequestQueue->isValid() || !mResultQueue->isValid()) {
        LOG(ERROR) << "Cannot make the metadata queues";
        return false;
    }

    mProcessingThread.post([this] { mProcessor = GpuProcessor::create(); });
    mProcessingThread.sync();
    if (!mProcessor) return false;

    mIdleThread = std::thread(&CameraSession::watchIdle, this);
    return true;
}

ScopedAStatus CameraSession::close() {
    std::lock_guard lock(mLock);
    if (mClosed.exchange(true)) return ScopedAStatus::ok();
    mRunningChanged.notify_all();

    releaseCamera();
    std::vector<std::pair<int32_t, int64_t>> keys;
    for (const auto& [key, buffer] : mBuffers) keys.push_back(key);
    removeBuffers(keys);
    mProcessingThread.post([this] {
        {
            std::lock_guard photoLock(mPhotoLock);
            mPhotoBuffers.clear();
        }
        mProcessor.reset();
    });
    mProcessingThread.sync();

    mCamera->requestCompleted.disconnect(this);
    mCamera->release();
    mReleased.set_value();
    return ScopedAStatus::ok();
}

ScopedAStatus CameraSession::configureStreams(const StreamConfiguration& configuration,
                                              std::vector<HalStream>* halStreams) {
    std::lock_guard lock(mLock);
    if (mClosed) return errorStatus(Status::INTERNAL_ERROR);
    if (!mInfo.isSupported(configuration)) {
        LOG(ERROR) << mInfo.id() << ": unsupported streams";
        return errorStatus(Status::ILLEGAL_ARGUMENT);
    }

    std::map<int32_t, StreamInfo> streams;
    halStreams->clear();
    for (const Stream& stream : configuration.streams) {
        StreamInfo info;
        info.size = {stream.width, stream.height};
        info.isJpeg = stream.format == PixelFormat::BLOB;
        info.isRaw = stream.format == PixelFormat::RAW16;
        info.bufferSize = static_cast<size_t>(std::max(stream.bufferSize, 0));

        HalStream halStream;
        halStream.id = stream.id;
        halStream.overrideFormat = stream.format;
        halStream.overrideDataSpace = stream.dataSpace;
        halStream.maxBuffers = CameraInfo::kPipelineDepth;
        if (info.isJpeg || info.isRaw) {
            halStream.producerUsage =
                    combine({BufferUsage::CAMERA_OUTPUT, BufferUsage::CPU_WRITE_OFTEN});
        } else {
            // The GPU gets the planes as linear images of their own. The CPU's
            // usage keeps the buffers linear, and tells their layout.
            halStream.producerUsage =
                    combine({BufferUsage::CAMERA_OUTPUT, BufferUsage::CPU_READ_RARELY});
        }
        if (stream.format == PixelFormat::IMPLEMENTATION_DEFINED) {
            const bool video = has(stream.usage, BufferUsage::VIDEO_ENCODER);
            info.isVideo = video;
            info.encoding = video ? Encoding::BT709_LIMITED : Encoding::BT601_FULL;
            halStream.overrideFormat = PixelFormat::YCBCR_420_888;
            halStream.overrideDataSpace =
                    video ? static_cast<Dataspace>(HAL_DATASPACE_V0_BT709) : Dataspace::JFIF;
        } else if (stream.dataSpace == static_cast<Dataspace>(HAL_DATASPACE_V0_BT709)) {
            info.encoding = Encoding::BT709_LIMITED;
        }
        streams[stream.id] = info;
        halStreams->push_back(std::move(halStream));
    }
    // An app that gets its video through the GPU has no stream for the encoder
    if (std::none_of(streams.begin(), streams.end(),
                     [](const auto& stream) { return stream.second.isVideo; })) {
        for (auto& [id, stream] : streams) stream.isVideo = !stream.isJpeg && !stream.isRaw;
    }

    // The buffers of streams that are gone, or are others now
    std::vector<std::pair<int32_t, int64_t>> removed;
    for (const auto& [key, buffer] : mBuffers) {
        const auto before = mStreams.find(key.first);
        const auto after = streams.find(key.first);
        if (before == mStreams.end() || after == streams.end() ||
            before->second.size != after->second.size ||
            before->second.isJpeg != after->second.isJpeg ||
            before->second.isRaw != after->second.isRaw) {
            removed.push_back(key);
        }
    }
    removeBuffers(removed);
    const bool raw = std::any_of(streams.begin(), streams.end(),
                                 [](const auto& stream) { return stream.second.isRaw; });
    mStreams = std::move(streams);
    mSettings.clear();

    // Within a sensor mode, the camera can go on
    const Size frameSize = mInfo.frameSizeFor(configuration.streams);
    if ((frameSize != mFrameSize || raw != mHasRawFrames) && !configureCamera(frameSize, raw)) {
        mStreams.clear();
        halStreams->clear();
        return errorStatus(Status::INTERNAL_ERROR);
    }
    return ScopedAStatus::ok();
}

ScopedAStatus CameraSession::configureStreamsV2(const StreamConfiguration& configuration,
                                                ConfigureStreamsRet* result) {
    return configureStreams(configuration, &result->halStreams);
}

bool CameraSession::configureCamera(Size frameSize, bool raw) {
    releaseCamera();

    std::vector<libcamera::StreamRole> roles = {libcamera::StreamRole::Viewfinder};
    if (raw) roles.push_back(libcamera::StreamRole::Raw);
    mConfiguration = mCamera->generateConfiguration(roles);
    if (!mConfiguration || mConfiguration->size() != roles.size()) return false;
    libcamera::StreamConfiguration& stream = mConfiguration->at(0);
    const libcamera::Size size(static_cast<unsigned int>(frameSize.width),
                               static_cast<unsigned int>(frameSize.height));
    stream.pixelFormat = libcamera::formats::ABGR8888;
    stream.size = size;
    stream.bufferCount = CameraInfo::kPipelineDepth;
    libcamera::StreamConfiguration* const rawStream = raw ? &mConfiguration->at(1) : nullptr;
    const Size rawSize = mInfo.pixelArray();
    const libcamera::Size wantedRawSize(static_cast<unsigned int>(rawSize.width),
                                        static_cast<unsigned int>(rawSize.height));
    if (raw) {
        rawStream->pixelFormat = mInfo.rawFormat();
        rawStream->size = wantedRawSize;
        rawStream->bufferCount = CameraInfo::kPipelineDepth;
    }
    if (mConfiguration->validate() == libcamera::CameraConfiguration::Invalid ||
        stream.pixelFormat != libcamera::formats::ABGR8888 || stream.size != size) {
        LOG(ERROR) << mInfo.id() << ": no frames of " << size;
        return false;
    }
    if (raw && (rawStream->pixelFormat != mInfo.rawFormat() || rawStream->size != wantedRawSize)) {
        LOG(ERROR) << mInfo.id() << ": no raw frames of " << wantedRawSize;
        return false;
    }
    if (const int error = mCamera->configure(mConfiguration.get()); error != 0) {
        LOG(ERROR) << mInfo.id() << ": cannot configure the camera: " << strerror(-error);
        return false;
    }

    mAllocator = std::make_unique<libcamera::FrameBufferAllocator>(mCamera);
    if (const int count = mAllocator->allocate(stream.stream()); count <= 0) {
        LOG(ERROR) << mInfo.id() << ": cannot allocate frames: " << strerror(-count);
        return false;
    }

    if (raw) {
        const int count = mAllocator->allocate(rawStream->stream());
        if (count < static_cast<int>(mAllocator->buffers(stream.stream()).size())) {
            LOG(ERROR) << mInfo.id() << ": cannot allocate raw frames: " << count;
            return false;
        }
    }

    std::vector<std::unique_ptr<Slot>> slots;
    for (const auto& buffer : mAllocator->buffers(stream.stream())) {
        auto slot = std::make_unique<Slot>();
        slot->buffer = buffer.get();
        slot->request = mCamera->createRequest(slots.size());
        if (!slot->request || slot->request->addBuffer(stream.stream(), buffer.get()) != 0) {
            LOG(ERROR) << mInfo.id() << ": cannot make a request";
            return false;
        }
        if (raw) {
            libcamera::FrameBuffer* const rawBuffer =
                    mAllocator->buffers(rawStream->stream())[slots.size()].get();
            slot->rawFrame = RawFrame::map(rawBuffer->planes()[0].fd.get(), rawSize,
                                           rawStream->stride);
            if (!slot->rawFrame ||
                slot->request->addBuffer(rawStream->stream(), rawBuffer) != 0) {
                LOG(ERROR) << mInfo.id() << ": cannot make a request with a raw frame";
                return false;
            }
        }
        slots.push_back(std::move(slot));
    }

    bool imported = false;
    mProcessingThread.post([&] {
        imported = std::all_of(slots.begin(), slots.end(), [&](const auto& slot) {
            const libcamera::FrameBuffer::Plane& plane = slot->buffer->planes()[0];
            slot->frame = mProcessor->importFrame(plane.fd.get(), frameSize, stream.stride);
            return slot->frame != nullptr;
        });
        if (!imported) slots.clear();
    });
    mProcessingThread.sync();
    if (!imported) return false;

    const libcamera::ControlInfoMap& available = mCamera->controls();
    const auto limits = available.find(&libcamera::controls::FrameDurationLimits);
    const int64_t shortestUs = limits != available.end() ? limits->second.min().get<int64_t>() : 0;
    mReadout = mInfo.readoutOf(frameSize);
    // All of the frame, however wide it is
    mFacePictureSize = {FaceDetector::kMaxPictureLength,
                        (FaceDetector::kMaxPictureLength * frameSize.height / frameSize.width) &
                                ~1};
    mLineNs = static_cast<float>(shortestUs) * 1000 / static_cast<float>(mReadout.frameLength);
    const float pixelsPerMillimeter = 1000 / mInfo.pixelMicrometers() *
                                      static_cast<float>(frameSize.width) /
                                      static_cast<float>(mInfo.activeArray().width);
    mStabilizer =
            std::make_unique<Stabilizer>(frameSize, mInfo.focalLength() * pixelsPerMillimeter);
    mTranslator = std::make_unique<ControlTranslator>(mInfo, available, frameSize);
    mSlots = std::move(slots);
    mFrameSize = frameSize;
    mHasRawFrames = raw;

    std::lock_guard slotLock(mSlotLock);
    for (const auto& slot : mSlots) mFreeSlots.push_back(slot.get());
    return true;
}

void CameraSession::releaseCamera() {
    stopCamera();
    {
        std::lock_guard slotLock(mSlotLock);
        mFreeSlots.clear();
    }
    mFaceThread.sync();
    // The frames are the GPU's, too
    mProcessingThread.post([this] {
        mSlots.clear();
        mFacePicture.reset();
    });
    mProcessingThread.sync();
    mTranslator.reset();
    mAllocator.reset();
    mConfiguration.reset();
    mFrameSize = {};
    mHasRawFrames = false;
}

bool CameraSession::startCamera() {
    if (mRunning) return true;
    if (const int error = mCamera->start(); error != 0) {
        LOG(ERROR) << mInfo.id() << ": cannot start the camera: " << strerror(-error);
        return false;
    }
    mRunning = true;
    mRunningChanged.notify_all();
    return true;
}

void CameraSession::stopCamera() {
    if (mRunning) {
        // Completes all requests, as cancelled if they weren't processed yet
        mCamera->stop();
        mGyroscope.stop();
        mRunning = false;
    }
    mProcessingThread.sync();
    mPhotoThread.sync();
}

void CameraSession::watchIdle() {
    pthread_setname_np(pthread_self(), "CameraIdle");

    std::unique_lock lock(mLock);
    ::android::base::ScopedLockAssertion assumeLocked(mLock);
    while (!mClosed) {
        if (!mRunning) {
            mRunningChanged.wait(lock);
            continue;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now < mLastRequest + kIdleTimeout) {
            mRunningChanged.wait_until(lock, mLastRequest + kIdleTimeout);
        } else if (!allSlotsFree()) {
            mRunningChanged.wait_until(lock, now + kIdleTimeout);
        } else {
            // The next request starts it again, with the exposure, white
            // balance and focus that it had: only configuring resets them
            stopCamera();
        }
    }
}

void CameraSession::removeBuffers(const std::vector<std::pair<int32_t, int64_t>>& keys) {
    std::vector<std::shared_ptr<GrallocBuffer>> removed;
    for (const auto& key : keys) {
        if (auto node = mBuffers.extract(key)) removed.push_back(std::move(node.mapped()));
    }
    if (removed.empty()) return;
    // A frame in progress may still use a buffer. This comes after it.
    mProcessingThread.post([removed = std::move(removed)] {
        for (const auto& buffer : removed) buffer->releasePicture();
    });
}

ScopedAStatus CameraSession::constructDefaultRequestSettings(RequestTemplate type,
                                                             AidlMetadata* settings) {
    if (mClosed) return errorStatus(Status::INTERNAL_ERROR);
    *settings = toAidl(mInfo.defaultSettings(type));
    if (settings->metadata.empty()) return errorStatus(Status::ILLEGAL_ARGUMENT);
    return ScopedAStatus::ok();
}

ScopedAStatus CameraSession::flush() {
    if (mClosed) return errorStatus(Status::INTERNAL_ERROR);
    // There are few enough requests in progress that they are over before the
    // camera would have stopped and started again
    if (!waitForAllSlots()) {
        LOG(ERROR) << mInfo.id() << ": the camera doesn't give frames, stopping it";
        std::lock_guard lock(mLock);
        stopCamera();
    }
    mPhotoThread.sync();
    return ScopedAStatus::ok();
}

ScopedAStatus CameraSession::getCaptureRequestMetadataQueue(MetadataQueueDescriptor* queue) {
    if (mClosed) return errorStatus(Status::INTERNAL_ERROR);
    *queue = mRequestQueue->dupeDesc();
    return ScopedAStatus::ok();
}

ScopedAStatus CameraSession::getCaptureResultMetadataQueue(MetadataQueueDescriptor* queue) {
    if (mClosed) return errorStatus(Status::INTERNAL_ERROR);
    *queue = mResultQueue->dupeDesc();
    return ScopedAStatus::ok();
}

ScopedAStatus CameraSession::isReconfigurationRequired(const AidlMetadata&, const AidlMetadata&,
                                                       bool* required) {
    // The frame rate can change with each request
    *required = false;
    return ScopedAStatus::ok();
}

ScopedAStatus CameraSession::processCaptureRequest(const std::vector<CaptureRequest>& requests,
                                                   const std::vector<BufferCache>& removed,
                                                   int32_t* processed) {
    *processed = 0;
    std::lock_guard lock(mLock);
    if (mClosed) return errorStatus(Status::INTERNAL_ERROR);

    std::vector<std::pair<int32_t, int64_t>> keys;
    keys.reserve(removed.size());
    for (const BufferCache& cache : removed) keys.emplace_back(cache.streamId, cache.bufferId);
    removeBuffers(keys);

    for (const CaptureRequest& request : requests) {
        if (const Status status = processRequest(request); status != Status::OK) {
            return errorStatus(status);
        }
        (*processed)++;
    }
    return ScopedAStatus::ok();
}

CameraSession::Status CameraSession::processRequest(const CaptureRequest& request) {
    Capture capture;
    capture.frameNumber = request.frameNumber;
    if (const Status status = takeSettings(request); status != Status::OK) return status;
    if (const Status status = takeOutputs(request, &capture.outputs); status != Status::OK) {
        return status;
    }
    capture.settings = mSettings;

    Slot* const slot = waitForSlot();
    if (slot == nullptr) {
        notifyError(0, -1, ErrorCode::ERROR_DEVICE);
        return Status::INTERNAL_ERROR;
    }
    mLastRequest = std::chrono::steady_clock::now();
    slot->capture = std::move(capture);
    std::optional<Rect> face;
    if (hasFacePriority(mSettings)) {
        std::lock_guard faceLock(mFaceLock);
        if (!mFaces.empty()) face = mFaces.front().bounds;
    }
    slot->request->controls().merge(mTranslator->toControls(mSettings, face));
    if (!startCamera() || mCamera->queueRequest(slot->request.get()) != 0) {
        LOG(ERROR) << mInfo.id() << ": cannot start a request";
        returnSlot(slot);
        notifyError(0, -1, ErrorCode::ERROR_DEVICE);
        return Status::INTERNAL_ERROR;
    }
    // Only while it is needed: it takes the sensors' processor and the CPU
    if (stabilizationMode(mSettings) != ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF) {
        mGyroscope.start();
    } else {
        mGyroscope.stop();
    }
    return Status::OK;
}

CameraSession::Status CameraSession::takeSettings(const CaptureRequest& request) {
    CameraMetadata settings;
    if (request.fmqSettingsSize > 0) {
        if (static_cast<size_t>(request.fmqSettingsSize) > kMetadataQueueSize) {
            return Status::ILLEGAL_ARGUMENT;
        }
        std::vector<uint8_t> bytes(static_cast<size_t>(request.fmqSettingsSize));
        if (!mRequestQueue->read(reinterpret_cast<int8_t*>(bytes.data()), bytes.size())) {
            LOG(ERROR) << "Cannot read a request's settings";
            return Status::ILLEGAL_ARGUMENT;
        }
        settings = fromAidl(bytes);
    } else if (!request.settings.metadata.empty()) {
        settings = fromAidl(request.settings.metadata);
    } else {
        // The same as the last ones, if there are some
        return mSettings.isEmpty() ? Status::ILLEGAL_ARGUMENT : Status::OK;
    }
    if (settings.isEmpty()) {
        LOG(ERROR) << "A request's settings are malformed";
        return Status::ILLEGAL_ARGUMENT;
    }
    mSettings.acquire(settings);
    return Status::OK;
}

CameraSession::Status CameraSession::takeOutputs(const CaptureRequest& request,
                                                 std::vector<Output>* outputs) {
    // No reprocessing
    if (request.inputBuffer.streamId != -1 || request.outputBuffers.empty()) {
        return Status::ILLEGAL_ARGUMENT;
    }
    for (const StreamBuffer& requested : request.outputBuffers) {
        const auto stream = mStreams.find(requested.streamId);
        if (stream == mStreams.end()) {
            LOG(ERROR) << "No stream " << requested.streamId;
            return Status::ILLEGAL_ARGUMENT;
        }

        // Only the first request with a buffer has its handle
        std::shared_ptr<GrallocBuffer>& buffer = mBuffers[{requested.streamId, requested.bufferId}];
        if (!buffer && !requested.buffer.fds.empty()) {
            buffer = GrallocBuffer::import(requested.buffer);
        }
        if (!buffer) {
            LOG(ERROR) << "No buffer " << requested.bufferId << " in stream " << requested.streamId;
            mBuffers.erase({requested.streamId, requested.bufferId});
            return Status::ILLEGAL_ARGUMENT;
        }

        Output output;
        output.streamId = requested.streamId;
        output.bufferId = requested.bufferId;
        output.stream = stream->second;
        output.buffer = buffer;
        if (!requested.acquireFence.fds.empty()) {
            output.acquireFence.reset(dup(requested.acquireFence.fds[0].get()));
        }
        outputs->push_back(std::move(output));
    }
    return Status::OK;
}

CameraSession::Slot* CameraSession::waitForSlot() {
    std::unique_lock lock(mSlotLock);
    ::android::base::ScopedLockAssertion assumeLocked(mSlotLock);
    const auto deadline = std::chrono::steady_clock::now() + kFrameTimeout;
    while (mFreeSlots.empty()) {
        if (mSlotReturned.wait_until(lock, deadline) == std::cv_status::timeout &&
            mFreeSlots.empty()) {
            LOG(ERROR) << mInfo.id() << ": no frame in time";
            return nullptr;
        }
    }
    Slot* const slot = mFreeSlots.back();
    mFreeSlots.pop_back();
    return slot;
}

bool CameraSession::waitForAllSlots() {
    std::unique_lock lock(mSlotLock);
    ::android::base::ScopedLockAssertion assumeLocked(mSlotLock);
    const auto deadline = std::chrono::steady_clock::now() + kFrameTimeout;
    while (mFreeSlots.size() != mSlots.size()) {
        if (mSlotReturned.wait_until(lock, deadline) == std::cv_status::timeout) {
            return mFreeSlots.size() == mSlots.size();
        }
    }
    return true;
}

bool CameraSession::allSlotsFree() {
    std::lock_guard lock(mSlotLock);
    return mFreeSlots.size() == mSlots.size();
}

void CameraSession::returnSlot(Slot* slot) {
    slot->capture = {};
    slot->request->reuse(libcamera::Request::ReuseBuffers);
    {
        std::lock_guard lock(mSlotLock);
        mFreeSlots.push_back(slot);
    }
    mSlotReturned.notify_all();
}

void CameraSession::onRequestCompleted(libcamera::Request* request) {
    Slot* const slot = mSlots[request->cookie()].get();
    mProcessingThread.post([this, slot] { processFrame(slot); });
}

void CameraSession::processFrame(Slot* slot) {
    const libcamera::Request& request = *slot->request;
    Capture& capture = slot->capture;
    if (request.status() != libcamera::Request::RequestComplete ||
        slot->buffer->metadata().status != libcamera::FrameMetadata::FrameSuccess) {
        failCapture(&capture);
        returnSlot(slot);
        return;
    }

    CameraMetadata& metadata = capture.settings;
    mTranslator->toResult(request.metadata(), &metadata);

    // libcamera has the time when the frame was in memory. Android wants the
    // start of its first line's exposure, and never one twice.
    const auto readoutLengthNs = static_cast<int64_t>(mLineNs * static_cast<float>(mReadout.lines));
    const int64_t readoutNs =
            request.metadata().get(libcamera::controls::SensorTimestamp).value_or(monotonicNs()) -
            readoutLengthNs;
    const int64_t exposureNs = metadata.find(ANDROID_SENSOR_EXPOSURE_TIME).data.i64[0];
    const int64_t timestampNs = std::max(readoutNs - exposureNs, mLastTimestampNs + 1);
    mLastTimestampNs = timestampNs;
    metadata.update(ANDROID_SENSOR_TIMESTAMP, &timestampNs, 1);
    metadata.update(ANDROID_SENSOR_ROLLING_SHUTTER_SKEW, &readoutLengthNs, 1);

    NotifyMsg shutter;
    shutter.set<NotifyMsg::Tag::shutter>(ShutterMsg{.frameNumber = capture.frameNumber,
                                                    .timestamp = timestampNs,
                                                    .readoutTimestamp = timestampNs + exposureNs});
    mCallback->notify({shutter});

    const Rect region = mInfo.cropRegion(metadata);
    const int32_t regionValues[] = {
            static_cast<int32_t>(region.left), static_cast<int32_t>(region.top),
            static_cast<int32_t>(region.width), static_cast<int32_t>(region.height)};
    metadata.update(ANDROID_SCALER_CROP_REGION, regionValues, 4);

    followMotion(capture, region, readoutNs - exposureNs, readoutNs);

    addFaces(&metadata);

    // All the pictures of the frame, then the results
    GpuProcessor::Settings settings = processingSettings(metadata);
    const std::optional<ToneCurve> toneCurve = toneCurveOf(metadata);
    if (toneCurve) settings.toneCurve = &*toneCurve;
    std::vector<StreamBuffer> finished;
    std::vector<Photo> photos;
    std::vector<int32_t> failedStreams;
    for (Output& output : capture.outputs) {
        const Rect crop = cropFor(output.stream, region);
        if (output.stream.isJpeg) {
            photos.push_back(preparePhoto(capture.frameNumber, metadata, std::move(output),
                                          *slot->frame, crop, settings));
            continue;
        }
        const bool filled =
                waitForFence(&output.acquireFence) &&
                (output.stream.isRaw ? copyRawFrame(*slot->rawFrame, output)
                                     : drawPicture(*slot->frame, *output.buffer, output.stream.size,
                                                   crop, isStabilized(metadata, output.stream),
                                                   output.stream.encoding, settings));
        if (!filled) failedStreams.push_back(output.streamId);
        finished.push_back(finishBuffer(&output, filled));
    }
    const std::optional<Rect> facePart = drawFacePicture(*slot->frame, region, metadata);
    if (mProcessor->finish()) {
        if (facePart) {
            mFindingFaces = true;
            mFaceThread.post([this, shown = *facePart] { findFaces(shown); });
        }
    } else {
        failedStreams.clear();
        for (StreamBuffer& buffer : finished) {
            buffer.status = BufferStatus::ERROR;
            failedStreams.push_back(buffer.streamId);
        }
        for (Photo& photo : photos) photo.failed = true;
    }

    for (const int32_t stream : failedStreams) {
        notifyError(capture.frameNumber, stream, ErrorCode::ERROR_BUFFER);
    }
    sendResult(capture.frameNumber, &metadata, std::move(finished));
    returnSlot(slot);

    for (Photo& photo : photos) {
        // The task has to be copyable, which the fence isn't
        auto shared = std::make_shared<Photo>(std::move(photo));
        mPhotoThread.post([this, shared] { compressPhoto(shared.get()); });
    }
}

bool CameraSession::isStabilized(const CameraMetadata& settings, const StreamInfo& stream) {
    switch (stabilizationMode(settings)) {
        case ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_ON:
            return stream.isVideo;
        case ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_PREVIEW_STABILIZATION:
            // Photos too, to show the same as the preview
            return !stream.isRaw;
        default:
            return false;
    }
}

Rect CameraSession::cropFor(const StreamInfo& stream, const Rect& region) const {
    return activeArrayToFrame(cropToAspect(region, stream.size), mInfo.activeArray(), mFrameSize);
}

void CameraSession::followMotion(const Capture& capture, const Rect& region,
                                 int64_t exposureStartNs, int64_t exposureEndNs) {
    std::vector<Rect> crops;
    for (const Output& output : capture.outputs) {
        if (isStabilized(capture.settings, output.stream)) {
            crops.push_back(cropFor(output.stream, region));
        }
    }
    if (crops.empty()) return;

    // Wide frames are the middle of what the sensor reads
    const auto linesAbove = static_cast<float>(mReadout.lines - mFrameSize.height) / 2;
    const int64_t firstLineNs = std::midpoint(exposureStartNs, exposureEndNs) +
                                static_cast<int64_t>(linesAbove * mLineNs);
    mStabilizer->nextFrame(mGyroscope.motion(), {firstLineNs, mLineNs}, crops);
}

std::optional<Rect> CameraSession::drawFacePicture(const GpuProcessor::Frame& frame,
                                                   const Rect& region,
                                                   const CameraMetadata& settings) {
    if (!wantsFaceRectangles(settings) && !hasFacePriority(settings)) {
        std::lock_guard lock(mFaceLock);
        mFaces.clear();
        return std::nullopt;
    }
    const int64_t now = monotonicNs();
    if (mFindingFaces || now - mLastFacePictureNs < kFaceIntervalNs) return std::nullopt;
    mLastFacePictureNs = now;

    if (!mFacePicture) {
        mFacePicture = GrallocBuffer::allocateNv12(mFacePictureSize);
        if (!mFacePicture) return std::nullopt;
    }
    const Rect shown = cropToAspect(region, mFacePictureSize);
    if (!drawPicture(frame, *mFacePicture, mFacePictureSize,
                     activeArrayToFrame(shown, mInfo.activeArray(), mFrameSize),
                     false /* not stabilized */, Encoding::BT601_FULL, {})) {
        return std::nullopt;
    }
    return shown;
}

void CameraSession::findFaces(const Rect& shown) {
    if (!mFaceDetector) mFaceDetector = FaceDetector::create();
    std::vector<Face> faces;
    if (mFaceDetector) {
        const auto width = static_cast<size_t>(mFacePictureSize.width);
        std::vector<uint8_t> luma(width * mFacePictureSize.height);
        const bool read = mFacePicture->readNv12(mFacePictureSize, [&](const Nv12View& view) {
            for (int32_t y = 0; y < mFacePictureSize.height; y++) {
                std::copy_n(view.luma + y * view.lumaStride, width, luma.begin() + y * width);
            }
        });
        if (read) faces = mFaceDetector->detect(luma, mFacePictureSize);
    }
    const float scale = shown.width / static_cast<float>(mFacePictureSize.width);
    for (Face& face : faces) {
        face.bounds = {shown.left + face.bounds.left * scale, shown.top + face.bounds.top * scale,
                       face.bounds.width * scale, face.bounds.height * scale};
    }

    // A face that is gone for only a moment stays: the tablet may have been
    // turned, or its owner may have blinked
    mPicturesWithoutFaces = faces.empty() ? mPicturesWithoutFaces + 1 : 0;
    if (!faces.empty() || mPicturesWithoutFaces >= FaceDetector::kSides) {
        std::lock_guard lock(mFaceLock);
        mFaces = std::move(faces);
    }
    mFindingFaces = false;
}

void CameraSession::addFaces(CameraMetadata* metadata) {
    if (!wantsFaceRectangles(*metadata)) return;
    // Room for one, as there has to be something to point at without faces
    std::vector<int32_t> rectangles;
    std::vector<uint8_t> scores;
    rectangles.reserve(4);
    scores.reserve(1);
    {
        std::lock_guard lock(mFaceLock);
        for (const Face& face : mFaces) {
            const Rect& bounds = face.bounds;
            rectangles.insert(rectangles.end(), {static_cast<int32_t>(bounds.left),
                                                 static_cast<int32_t>(bounds.top),
                                                 static_cast<int32_t>(bounds.left + bounds.width),
                                                 static_cast<int32_t>(bounds.top + bounds.height)});
            scores.push_back(static_cast<uint8_t>(std::clamp(face.score * 100, 1.0f, 100.0f)));
        }
    }
    metadata->update(ANDROID_STATISTICS_FACE_RECTANGLES, rectangles.data(), rectangles.size());
    metadata->update(ANDROID_STATISTICS_FACE_SCORES, scores.data(), scores.size());
}

bool CameraSession::copyRawFrame(const RawFrame& frame, const Output& output) {
    return output.buffer->writeRaw16(output.stream.size, [&frame](uint8_t* data, size_t stride) {
        return frame.unpack(data, stride);
    });
}

void CameraSession::failCapture(Capture* capture) {
    notifyError(capture->frameNumber, -1, ErrorCode::ERROR_REQUEST);
    std::vector<StreamBuffer> buffers;
    for (Output& output : capture->outputs) buffers.push_back(finishBuffer(&output, false));
    sendResult(capture->frameNumber, nullptr, std::move(buffers));
}

CameraSession::StreamBuffer CameraSession::finishBuffer(Output* output, bool filled) {
    StreamBuffer buffer;
    buffer.streamId = output->streamId;
    buffer.bufferId = output->bufferId;
    buffer.status = filled ? BufferStatus::OK : BufferStatus::ERROR;
    if (output->acquireFence.ok()) {
        // Nobody waited for it: the buffer's next user has to
        buffer.releaseFence.fds.emplace_back(output->acquireFence.release());
    }
    return buffer;
}

GpuProcessor::Settings CameraSession::processingSettings(const CameraMetadata& settings) const {
    GpuProcessor::Settings result;
    // Each pixel of the smaller sensor modes is made of several
    const float binning =
            static_cast<float>(mInfo.activeArray().width) / static_cast<float>(mFrameSize.width);
    result.noise = kNoise * std::sqrt(mTranslator->gain()) / binning;

    const camera_metadata_ro_entry denoise = settings.find(ANDROID_NOISE_REDUCTION_MODE);
    if (denoise.count > 0) {
        if (denoise.data.u8[0] == ANDROID_NOISE_REDUCTION_MODE_FAST) result.denoiseRadius = 1;
        if (denoise.data.u8[0] == ANDROID_NOISE_REDUCTION_MODE_HIGH_QUALITY) {
            result.denoiseRadius = 2;
        }
    }
    const camera_metadata_ro_entry edge = settings.find(ANDROID_EDGE_MODE);
    if (edge.count > 0) {
        if (edge.data.u8[0] == ANDROID_EDGE_MODE_FAST) result.sharpness = kFastSharpness;
        if (edge.data.u8[0] == ANDROID_EDGE_MODE_HIGH_QUALITY) {
            result.sharpness = kHighQualitySharpness;
        }
    }
    return result;
}

bool CameraSession::drawPicture(const GpuProcessor::Frame& frame, GrallocBuffer& buffer, Size size,
                                const Rect& crop, bool stabilized, Encoding encoding,
                                GpuProcessor::Settings settings) {
    const GpuProcessor::Picture* const picture = buffer.picture(*mProcessor, size);
    if (picture == nullptr) return false;
    settings.crop = stabilized ? Stabilizer::shownPart(crop) : crop;
    settings.encoding = encoding;
    Warp warp;
    if (stabilized) {
        warp = mStabilizer->warp(crop);
        settings.warp = &warp;
    }
    return mProcessor->draw(frame, *picture, settings);
}

CameraSession::Photo CameraSession::preparePhoto(int32_t frameNumber,
                                                 const CameraMetadata& metadata, Output output,
                                                 const GpuProcessor::Frame& frame, const Rect& crop,
                                                 const GpuProcessor::Settings& settings) {
    Photo photo;
    photo.frameNumber = frameNumber;
    photo.metadata = metadata;
    photo.output = std::move(output);

    const Size size = photo.output.stream.size;
    Size thumbnailSize;
    const camera_metadata_ro_entry thumbnail = metadata.find(ANDROID_JPEG_THUMBNAIL_SIZE);
    if (thumbnail.count == 2 && thumbnail.data.i32[0] > 0 && thumbnail.data.i32[1] > 0 &&
        thumbnail.data.i32[0] <= size.width && thumbnail.data.i32[1] <= size.height) {
        thumbnailSize = {thumbnail.data.i32[0] & ~1, thumbnail.data.i32[1] & ~1};
    }

    const bool stabilized = isStabilized(metadata, photo.output.stream);

    // Reuse the last photo's buffers, if they are free and fit
    PhotoBuffers& pictures = photo.pictures;
    {
        std::lock_guard lock(mPhotoLock);
        if (!mPhotoBuffers.empty()) {
            pictures = std::move(mPhotoBuffers.back());
            mPhotoBuffers.pop_back();
        }
    }
    if (pictures.size != size) {
        if (pictures.main) pictures.main->releasePicture();
        pictures.main = GrallocBuffer::allocateNv12(size);
        pictures.size = size;
    }
    if (pictures.thumbnailSize != thumbnailSize) {
        if (pictures.thumbnail) pictures.thumbnail->releasePicture();
        pictures.thumbnail =
                thumbnailSize.width > 0 ? GrallocBuffer::allocateNv12(thumbnailSize) : nullptr;
        pictures.thumbnailSize = thumbnailSize;
    }

    photo.failed = !pictures.main || !drawPicture(frame, *pictures.main, size, crop, stabilized,
                                                  Encoding::BT601_FULL, settings);
    // A photo without its thumbnail is still one
    if (pictures.thumbnail &&
        !drawPicture(frame, *pictures.thumbnail, thumbnailSize, cropToAspect(crop, thumbnailSize),
                     stabilized, Encoding::BT601_FULL, settings)) {
        pictures.thumbnail->releasePicture();
        pictures.thumbnail.reset();
        pictures.thumbnailSize = {};
    }
    return photo;
}

void CameraSession::compressPhoto(Photo* photo) {
    PhotoBuffers& pictures = photo->pictures;
    Output& output = photo->output;
    size_t jpegSize = 0;
    if (!photo->failed && output.stream.bufferSize > sizeof(CameraBlob) &&
        waitForFence(&output.acquireFence)) {
        std::vector<uint8_t> thumbnail;
        if (pictures.thumbnail) {
            thumbnail.resize(kMaxThumbnailBytes);
            size_t thumbnailBytes = 0;
            pictures.thumbnail->readNv12(pictures.thumbnailSize, [&](const Nv12View& view) {
                thumbnailBytes = encodeJpeg(
                        view, jpegQuality(photo->metadata, ANDROID_JPEG_THUMBNAIL_QUALITY), {},
                        thumbnail);
            });
            thumbnail.resize(thumbnailBytes);
        }
        const std::vector<uint8_t> exif = makeExif(photo->metadata, pictures.size, thumbnail);

        output.buffer->writeBlob(output.stream.bufferSize, [&](std::span<uint8_t> blob) {
            // The camera service finds the JPEG's size at the buffer's end
            const std::span<uint8_t> content = blob.first(blob.size() - sizeof(CameraBlob));
            pictures.main->readNv12(pictures.size, [&](const Nv12View& view) {
                jpegSize = encodeJpeg(view, jpegQuality(photo->metadata, ANDROID_JPEG_QUALITY),
                                      exif, content);
            });
            const CameraBlob trailer = {.blobId = CameraBlobId::JPEG,
                                        .blobSizeBytes = static_cast<int32_t>(jpegSize)};
            memcpy(blob.data() + content.size(), &trailer, sizeof(trailer));
        });
    }

    if (pictures.main) {
        std::lock_guard lock(mPhotoLock);
        if (mPhotoBuffers.size() < kMaxPhotoBuffers) mPhotoBuffers.push_back(std::move(pictures));
    }
    if (pictures.main || pictures.thumbnail) {
        // Not kept. The GPU's part of them belongs to the other thread.
        mProcessingThread.post([main = pictures.main, thumbnail = pictures.thumbnail] {
            if (main) main->releasePicture();
            if (thumbnail) thumbnail->releasePicture();
        });
    }

    if (jpegSize == 0) {
        notifyError(photo->frameNumber, output.streamId, ErrorCode::ERROR_BUFFER);
    }
    std::vector<StreamBuffer> buffers;
    buffers.push_back(finishBuffer(&output, jpegSize != 0));
    sendResult(photo->frameNumber, nullptr, std::move(buffers));
}

void CameraSession::notifyError(int32_t frameNumber, int32_t streamId, ErrorCode error) {
    NotifyMsg message;
    message.set<NotifyMsg::Tag::error>(
            ErrorMsg{.frameNumber = frameNumber, .errorStreamId = streamId, .errorCode = error});
    mCallback->notify({message});
}

void CameraSession::sendResult(int32_t frameNumber, const CameraMetadata* metadata,
                               std::vector<StreamBuffer> buffers) {
    std::vector<CaptureResult> results(1);
    CaptureResult& result = results[0];
    result.frameNumber = frameNumber;
    result.outputBuffers = std::move(buffers);
    result.inputBuffer.streamId = -1;
    if (metadata != nullptr) {
        result.partialResult = 1;
        result.result = toAidl(*metadata);
        std::vector<uint8_t>& bytes = result.result.metadata;
        // Only the processing thread has metadata, so the queue has one writer
        if (mResultQueue->write(reinterpret_cast<const int8_t*>(bytes.data()), bytes.size())) {
            result.fmqResultSize = static_cast<int64_t>(bytes.size());
            bytes.clear();
        }
    }
    if (const ScopedAStatus status = mCallback->processCaptureResult(results); !status.isOk()) {
        LOG(ERROR) << "Cannot return a result: " << status.getDescription();
    }
}

ScopedAStatus CameraSession::signalStreamFlush(const std::vector<int32_t>&, int32_t) {
    // For HALs that manage the buffers themselves
    return ScopedAStatus::ok();
}

ScopedAStatus CameraSession::switchToOffline(const std::vector<int32_t>&, CameraOfflineSessionInfo*,
                                             std::shared_ptr<ICameraOfflineSession>*) {
    return errorStatus(Status::OPERATION_NOT_SUPPORTED);
}

ScopedAStatus CameraSession::repeatingRequestEnd(int32_t, const std::vector<int32_t>&) {
    return ScopedAStatus::ok();
}

}  // namespace gts6lwifi
