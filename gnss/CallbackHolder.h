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

#include <functional>
#include <memory>
#include <mutex>
#include <utility>

#include <android-base/thread_annotations.h>
#include <android/binder_auto_utils.h>
#include <android/binder_ibinder.h>

namespace gts6lwifi::gnss {

// The callback that a client registered, until it registers another or dies
template <typename Callback>
class CallbackHolder {
  public:
    // on_death is called after the client's death, with the callback gone
    explicit CallbackHolder(std::function<void()> on_death)
        : on_death_(std::move(on_death)), recipient_(AIBinder_DeathRecipient_new(OnDeath)) {}

    void Set(const std::shared_ptr<Callback>& callback) EXCLUDES(mutex_) {
        std::lock_guard lock(mutex_);
        ClearLocked();
        callback_ = callback;
        // Fails if the client is dead already, and then nothing reaches it
        if (callback_) AIBinder_linkToDeath(callback_->asBinder().get(), recipient_.get(), this);
    }

    void Clear() EXCLUDES(mutex_) {
        std::lock_guard lock(mutex_);
        ClearLocked();
    }

    std::shared_ptr<Callback> Get() const EXCLUDES(mutex_) {
        std::lock_guard lock(mutex_);
        return callback_;
    }

  private:
    static void OnDeath(void* cookie) {
        auto* holder = static_cast<CallbackHolder*>(cookie);
        {
            std::lock_guard lock(holder->mutex_);
            // Another client may have come since
            if (!holder->callback_ || AIBinder_isAlive(holder->callback_->asBinder().get())) return;
            holder->callback_.reset();
        }
        holder->on_death_();
    }

    void ClearLocked() REQUIRES(mutex_) {
        if (!callback_) return;
        AIBinder_unlinkToDeath(callback_->asBinder().get(), recipient_.get(), this);
        callback_.reset();
    }

    const std::function<void()> on_death_;
    ndk::ScopedAIBinder_DeathRecipient recipient_;
    mutable std::mutex mutex_;
    std::shared_ptr<Callback> callback_ GUARDED_BY(mutex_);
};

}  // namespace gts6lwifi::gnss
