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

#include <C2Component.h>

#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace gts6lwifi {

// An encoder's interface, reporting CPU reads in its input usage: v4l2_codec2
// maps its first picture for the layout, and all if it has to convert them,
// but asks for pictures for the video encoder alone, which minigbm won't map
class EncoderInterface : public C2ComponentInterface {
  public:
    explicit EncoderInterface(std::shared_ptr<C2ComponentInterface> intf);

    C2String getName() const override { return mIntf->getName(); }
    c2_node_id_t getId() const override { return mIntf->getId(); }
    c2_status_t query_vb(const std::vector<C2Param*>& stackParams,
                         const std::vector<C2Param::Index>& heapParamIndices,
                         c2_blocking_t mayBlock,
                         std::vector<std::unique_ptr<C2Param>>* const heapParams) const override;
    c2_status_t config_vb(const std::vector<C2Param*>& params, c2_blocking_t mayBlock,
                          std::vector<std::unique_ptr<C2SettingResult>>* const failures) override {
        return mIntf->config_vb(params, mayBlock, failures);
    }
    c2_status_t createTunnel_sm(c2_node_id_t targetComponent) override {
        return mIntf->createTunnel_sm(targetComponent);
    }
    c2_status_t releaseTunnel_sm(c2_node_id_t targetComponent) override {
        return mIntf->releaseTunnel_sm(targetComponent);
    }
    c2_status_t querySupportedParams_nb(
            std::vector<std::shared_ptr<C2ParamDescriptor>>* const params) const override {
        return mIntf->querySupportedParams_nb(params);
    }
    c2_status_t querySupportedValues_vb(std::vector<C2FieldSupportedValuesQuery>& fields,
                                        c2_blocking_t mayBlock) const override {
        return mIntf->querySupportedValues_vb(fields, mayBlock);
    }

  private:
    const std::shared_ptr<C2ComponentInterface> mIntf;
};

/*
 * An encoder of v4l2_codec2, given NV12 or P010 for RGB pictures, as
 * SurfaceFlinger makes for a screen recording. The video encoder takes no RGB,
 * and v4l2_codec2 would convert it on the CPU: that is left to it only if the
 * GPU can't convert the first picture.
 *
 * Everything queued goes through a thread, in order, as converting a picture
 * takes longer than queue_nb() may.
 */
class Encoder : public C2Component {
  public:
    explicit Encoder(std::shared_ptr<C2Component> component);
    ~Encoder() override;

    c2_status_t setListener_vb(const std::shared_ptr<Listener>& listener,
                               c2_blocking_t mayBlock) override;
    c2_status_t queue_nb(std::list<std::unique_ptr<C2Work>>* const items) override;
    c2_status_t announce_nb(const std::vector<C2WorkOutline>& items) override {
        return mComponent->announce_nb(items);
    }
    c2_status_t flush_sm(flush_mode_t mode,
                         std::list<std::unique_ptr<C2Work>>* const flushedWork) override;
    c2_status_t drain_nb(drain_mode_t mode) override;
    c2_status_t start() override;
    c2_status_t stop() override;
    c2_status_t reset() override;
    c2_status_t release() override;
    std::shared_ptr<C2ComponentInterface> intf() override { return mIntf; }

  private:
    class Converter;

    // Converted pictures: v4l2_codec2 has two at the driver, one is being converted
    static constexpr size_t kPictures = 3;

    // Either of these
    struct Item {
        std::unique_ptr<C2Work> work;
        std::optional<drain_mode_t> drain;
    };

    // Shared with the pictures that the component has, which it may give back
    // after this encoder's end
    struct State {
        std::mutex lock;
        std::condition_variable changed;
        std::shared_ptr<Listener> listener;
        std::deque<Item> items;
        bool running = false;
        bool busy = false;    // the thread has an item that isn't in items anymore
        uint64_t passed = 0;  // how many it is done with
        std::array<bool, kPictures> taken = {};
    };

    bool enqueue(std::deque<Item>&& items);
    std::deque<Item> takeItems();
    void run();
    void stopThread();
    c2_status_t pass(Item item, Converter* converter);

    const std::shared_ptr<C2Component> mComponent;
    const std::shared_ptr<C2ComponentInterface> mIntf;
    const std::shared_ptr<State> mState = std::make_shared<State>();
    std::thread mThread;
};

}  // namespace gts6lwifi
