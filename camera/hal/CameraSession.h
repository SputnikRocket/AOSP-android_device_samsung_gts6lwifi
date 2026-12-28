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

#include <aidl/android/hardware/camera/common/Status.h>
#include <aidl/android/hardware/camera/device/BnCameraDeviceSession.h>
#include <aidl/android/hardware/camera/device/ICameraDeviceCallback.h>
#include <android-base/thread_annotations.h>
#include <android-base/unique_fd.h>
#include <fmq/AidlMessageQueue.h>
#include <libcamera/camera.h>
#include <libcamera/camera_manager.h>
#include <libcamera/framebuffer_allocator.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "CameraInfo.h"
#include "ControlTranslator.h"
#include "FaceDetector.h"
#include "GpuProcessor.h"
#include "GrallocBuffer.h"
#include "Gyroscope.h"
#include "RawFrame.h"
#include "Stabilizer.h"
#include "Worker.h"

namespace gts6lwifi {

/*
 * A camera in use. Each of Android's requests becomes one of libcamera's, for
 * one RGB frame of the sensor mode's size. The GPU makes the pictures for all
 * of the request's streams of it, on one thread, and photos are compressed on
 * another. With a raw stream, each request also has the raw frame that the RGB
 * one is made of.
 */
class CameraSession : public ::aidl::android::hardware::camera::device::BnCameraDeviceSession {
  public:
    using ICameraDeviceCallback = ::aidl::android::hardware::camera::device::ICameraDeviceCallback;
    using StreamConfiguration = ::aidl::android::hardware::camera::device::StreamConfiguration;
    using MetadataQueueDescriptor = ::aidl::android::hardware::common::fmq::MQDescriptor<
            int8_t, ::aidl::android::hardware::common::fmq::SynchronizedReadWrite>;

    // Returns nullptr if the camera or the GPU can't be used
    static std::shared_ptr<CameraSession> create(const CameraInfo& info,
                                                 std::shared_ptr<libcamera::CameraManager> manager,
                                                 std::shared_ptr<ICameraDeviceCallback> callback);
    // For create()
    CameraSession(const CameraInfo& info, std::shared_ptr<libcamera::CameraManager> manager,
                  std::shared_ptr<libcamera::Camera> camera,
                  std::shared_ptr<ICameraDeviceCallback> callback);
    ~CameraSession() override;

    bool isClosed() const { return mClosed; }
    // Ready once the session has let go of the camera. To be called once.
    std::future<void> released() { return mReleased.get_future(); }

    ndk::ScopedAStatus close() override;
    ndk::ScopedAStatus configureStreams(
            const StreamConfiguration& configuration,
            std::vector<::aidl::android::hardware::camera::device::HalStream>* halStreams) override;
    ndk::ScopedAStatus configureStreamsV2(
            const StreamConfiguration& configuration,
            ::aidl::android::hardware::camera::device::ConfigureStreamsRet* result) override;
    ndk::ScopedAStatus constructDefaultRequestSettings(
            ::aidl::android::hardware::camera::device::RequestTemplate type,
            AidlMetadata* settings) override;
    ndk::ScopedAStatus flush() override;
    ndk::ScopedAStatus getCaptureRequestMetadataQueue(MetadataQueueDescriptor* queue) override;
    ndk::ScopedAStatus getCaptureResultMetadataQueue(MetadataQueueDescriptor* queue) override;
    ndk::ScopedAStatus isReconfigurationRequired(const AidlMetadata& oldParameters,
                                                 const AidlMetadata& newParameters,
                                                 bool* required) override;
    ndk::ScopedAStatus processCaptureRequest(
            const std::vector<::aidl::android::hardware::camera::device::CaptureRequest>& requests,
            const std::vector<::aidl::android::hardware::camera::device::BufferCache>& removed,
            int32_t* processed) override;
    ndk::ScopedAStatus signalStreamFlush(const std::vector<int32_t>& streamIds,
                                         int32_t configurationCounter) override;
    ndk::ScopedAStatus switchToOffline(
            const std::vector<int32_t>& streams,
            ::aidl::android::hardware::camera::device::CameraOfflineSessionInfo* info,
            std::shared_ptr<::aidl::android::hardware::camera::device::ICameraOfflineSession>*
                    session) override;
    ndk::ScopedAStatus repeatingRequestEnd(int32_t frameNumber,
                                           const std::vector<int32_t>& streamIds) override;

  private:
    using MetadataQueue = ::android::AidlMessageQueue<
            int8_t, ::aidl::android::hardware::common::fmq::SynchronizedReadWrite>;
    using Status = ::aidl::android::hardware::camera::common::Status;
    using CaptureRequest = ::aidl::android::hardware::camera::device::CaptureRequest;
    using StreamBuffer = ::aidl::android::hardware::camera::device::StreamBuffer;
    using ErrorCode = ::aidl::android::hardware::camera::device::ErrorCode;
    using Stream = ::aidl::android::hardware::camera::device::Stream;

    struct StreamInfo {
        Size size;
        bool isJpeg = false;
        bool isRaw = false;
        bool isVideo = false;   // stabilised in Android's mode ON
        size_t bufferSize = 0;  // of a JPEG stream
        Encoding encoding = Encoding::BT601_FULL;
    };

    // A buffer to fill
    struct Output {
        int32_t streamId = -1;
        int64_t bufferId = 0;
        StreamInfo stream;
        std::shared_ptr<GrallocBuffer> buffer;
        ::android::base::unique_fd acquireFence;
    };

    // What Android wants of a frame
    struct Capture {
        int32_t frameNumber = 0;
        CameraMetadata settings;
        std::vector<Output> outputs;
    };

    // One of libcamera's requests, with its frame, and what it is used for
    struct Slot {
        std::unique_ptr<libcamera::Request> request;
        libcamera::FrameBuffer* buffer = nullptr;
        std::unique_ptr<RawFrame> rawFrame;  // if there is a raw stream
        std::unique_ptr<GpuProcessor::Frame> frame;  // for the processing thread
        Capture capture;
    };

    // The pictures that a photo is compressed from
    struct PhotoBuffers {
        Size size;
        Size thumbnailSize;
        std::shared_ptr<GrallocBuffer> main;
        std::shared_ptr<GrallocBuffer> thumbnail;  // if there is to be one
    };

    // A photo to compress
    struct Photo {
        int32_t frameNumber = 0;
        CameraMetadata metadata;
        Output output;
        PhotoBuffers pictures;
        bool failed = false;
    };

    bool initialize();

    bool startCamera() REQUIRES(mLock);
    void stopCamera() REQUIRES(mLock);
    bool configureCamera(Size frameSize, bool raw) REQUIRES(mLock);
    void releaseCamera() REQUIRES(mLock);
    // On a thread of its own: stops the camera when no requests come
    void watchIdle();
    void removeBuffers(const std::vector<std::pair<int32_t, int64_t>>& keys) REQUIRES(mLock);
    Status processRequest(const CaptureRequest& request) REQUIRES(mLock);
    Status takeSettings(const CaptureRequest& request) REQUIRES(mLock);
    Status takeOutputs(const CaptureRequest& request, std::vector<Output>* outputs) REQUIRES(mLock);

    Slot* waitForSlot();
    bool waitForAllSlots();
    bool allSlotsFree();
    void returnSlot(Slot* slot);

    // On libcamera's thread
    void onRequestCompleted(libcamera::Request* request);

    // On the processing thread
    void processFrame(Slot* slot);
    // Gets the stabiliser ready for the frame's pictures that are to be stable.
    // Its first line is exposed from one time to the other.
    void followMotion(const Capture& capture, const Rect& region, int64_t exposureStartNs,
                      int64_t exposureEndNs);
    static bool isStabilized(const CameraMetadata& settings, const StreamInfo& stream);
    // What a stream shows of the frame
    Rect cropFor(const StreamInfo& stream, const Rect& region) const;
    void failCapture(Capture* capture);
    static bool copyRawFrame(const RawFrame& frame, const Output& output);
    // Gives a buffer back to Android
    static StreamBuffer finishBuffer(Output* output, bool filled);
    GpuProcessor::Settings processingSettings(const CameraMetadata& settings) const;
    bool drawPicture(const GpuProcessor::Frame& frame, GrallocBuffer& buffer, Size size,
                     const Rect& crop, bool stabilized, Encoding encoding,
                     GpuProcessor::Settings settings);
    Photo preparePhoto(int32_t frameNumber, const CameraMetadata& metadata, Output output,
                       const GpuProcessor::Frame& frame, const Rect& crop,
                       const GpuProcessor::Settings& settings);

    // On the processing thread
    // Has the GPU draw a picture to find faces in, if it is time for one.
    // Returns the part of the active array that it shows.
    std::optional<Rect> drawFacePicture(const GpuProcessor::Frame& frame, const Rect& region,
                                        const CameraMetadata& settings);
    void addFaces(CameraMetadata* metadata);
    // On the face thread
    void findFaces(const Rect& shown);

    // On the photo thread
    void compressPhoto(Photo* photo);

    void notifyError(int32_t frameNumber, int32_t streamId, ErrorCode error);
    void sendResult(int32_t frameNumber, const CameraMetadata* metadata,
                    std::vector<StreamBuffer> buffers);

    const CameraInfo& mInfo;
    // The camera is only valid as long as its manager is there
    const std::shared_ptr<libcamera::CameraManager> mManager;
    const std::shared_ptr<libcamera::Camera> mCamera;
    const std::shared_ptr<ICameraDeviceCallback> mCallback;
    std::unique_ptr<MetadataQueue> mRequestQueue;
    std::unique_ptr<MetadataQueue> mResultQueue;  // for the processing thread
    std::atomic<bool> mClosed = false;
    std::promise<void> mReleased;

    Gyroscope mGyroscope;  // started and stopped with mLock

    std::mutex mLock;
    std::map<int32_t, StreamInfo> mStreams GUARDED_BY(mLock);
    std::map<std::pair<int32_t, int64_t>, std::shared_ptr<GrallocBuffer>> mBuffers
            GUARDED_BY(mLock);
    CameraMetadata mSettings GUARDED_BY(mLock);  // of the last request that had some
    std::unique_ptr<libcamera::CameraConfiguration> mConfiguration GUARDED_BY(mLock);
    std::unique_ptr<libcamera::FrameBufferAllocator> mAllocator GUARDED_BY(mLock);
    bool mRunning GUARDED_BY(mLock) = false;
    std::chrono::steady_clock::time_point mLastRequest GUARDED_BY(mLock);
    std::condition_variable mRunningChanged;  // or closed

    // These only change while no slot is in use
    Size mFrameSize;
    bool mHasRawFrames = false;
    CameraInfo::Readout mReadout = {};
    float mLineNs = 0;  // that the sensor takes for one of its lines
    std::unique_ptr<ControlTranslator> mTranslator;
    std::vector<std::unique_ptr<Slot>> mSlots;
    std::unique_ptr<Stabilizer> mStabilizer;
    Size mFacePictureSize;

    std::mutex mSlotLock;
    std::condition_variable mSlotReturned;
    std::vector<Slot*> mFreeSlots GUARDED_BY(mSlotLock);

    // For the processing thread
    std::unique_ptr<GpuProcessor> mProcessor;
    int64_t mLastTimestampNs = 0;
    int64_t mLastFacePictureNs = 0;

    // The picture is the face thread's while it is busy, and otherwise the
    // processing thread's
    std::atomic<bool> mFindingFaces = false;
    std::shared_ptr<GrallocBuffer> mFacePicture;
    std::unique_ptr<FaceDetector> mFaceDetector;  // for the face thread
    int mPicturesWithoutFaces = 0;                // for the face thread
    std::mutex mFaceLock;
    std::vector<Face> mFaces GUARDED_BY(mFaceLock);  // in the active array

    std::mutex mPhotoLock;
    std::vector<PhotoBuffers> mPhotoBuffers GUARDED_BY(mPhotoLock);  // for reuse

    // Last: their tasks use the others
    Worker mPhotoThread{"CameraPhoto"};
    Worker mFaceThread{"CameraFaces"};
    Worker mProcessingThread{"CameraFrames"};
    std::thread mIdleThread;
};

}  // namespace gts6lwifi
