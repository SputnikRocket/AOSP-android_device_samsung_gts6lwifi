/*
 * Copyright (C) 2022 The Android Open Source Project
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
 * AOSP's default audio HAL service (hardware/interfaces/audio/aidl/default,
 * main.cpp), with this device's primary, Bluetooth and USB modules, and its
 * sound trigger HAL, which shares the microphones with the primary module.
 */

#include <cstdlib>
#include <ctime>
#include <utility>
#include <vector>

#define LOG_TAG "AHAL_Main"
#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "BluetoothModule.h"
#include "HotwordDsp.h"
#include "MicInput.h"
#include "PrimaryModule.h"
#include "SoundTrigger.h"
#include "UsbModule.h"
#include "core-impl/AudioPolicyConfigXmlConverter.h"
#include "core-impl/ChildInterface.h"
#include "core-impl/Config.h"
#include "core-impl/Module.h"

using aidl::android::hardware::audio::core::ChildInterface;
using aidl::android::hardware::audio::core::Config;
using aidl::android::hardware::audio::core::Module;
using aidl::android::hardware::audio::core::gts6lwifi::BluetoothModule;
using aidl::android::hardware::audio::core::gts6lwifi::HotwordDsp;
using aidl::android::hardware::audio::core::gts6lwifi::MicInput;
using aidl::android::hardware::audio::core::gts6lwifi::PrimaryModule;
using aidl::android::hardware::audio::core::gts6lwifi::UsbModule;
using aidl::android::hardware::audio::core::internal::AudioPolicyConfigXmlConverter;
using aidl::android::hardware::soundtrigger3::gts6lwifi::SoundTrigger;

namespace {

ChildInterface<Module> createModule(const std::string& name,
                                    std::unique_ptr<Module::Configuration>&& config,
                                    const std::shared_ptr<MicInput>& micInput,
                                    const std::shared_ptr<HotwordDsp>& hotwordDsp) {
    ChildInterface<Module> result;
    {
        auto moduleType = Module::typeFromString(name);
        if (!moduleType.has_value()) {
            LOG(ERROR) << __func__ << ": module type \"" << name << "\" is not supported";
            return result;
        }
        std::shared_ptr<Module> module;
        if (*moduleType == Module::Type::DEFAULT) {
            module = ndk::SharedRefBase::make<PrimaryModule>(std::move(config), micInput,
                                                             hotwordDsp);
        } else if (*moduleType == Module::Type::BLUETOOTH) {
            module = ndk::SharedRefBase::make<BluetoothModule>(std::move(config));
        } else if (*moduleType == Module::Type::USB) {
            module = ndk::SharedRefBase::make<UsbModule>(std::move(config));
        } else {
            module = Module::createInstance(*moduleType, std::move(config));
        }
        if (module == nullptr) return result;
        result = std::move(module);
    }
    const std::string moduleFqn = std::string().append(Module::descriptor).append("/").append(name);
    binder_status_t status = AServiceManager_addService(result.getBinder(), moduleFqn.c_str());
    if (status != STATUS_OK) {
        LOG(ERROR) << __func__ << ": failed to register service for \"" << moduleFqn << "\"";
        return ChildInterface<Module>();
    }
    return result;
}

}  // namespace

int main() {
    // Random values are used in the implementation.
    std::srand(std::time(nullptr));

    ABinderProcess_setThreadPoolMaxThreadCount(16);
    ABinderProcess_startThreadPool();

    AudioPolicyConfigXmlConverter audioPolicyConverter{
            ::android::audio_get_audio_policy_config_file()};

    auto config = ndk::SharedRefBase::make<Config>(audioPolicyConverter);
    const std::string configFqn = std::string().append(Config::descriptor).append("/default");
    binder_status_t status =
            AServiceManager_addService(config->asBinder().get(), configFqn.c_str());
    if (status != STATUS_OK) {
        LOG(ERROR) << "failed to register service for \"" << configFqn << "\"";
    }

    const auto micInput = std::make_shared<MicInput>();
    const auto hotwordDsp = std::make_shared<HotwordDsp>(micInput);

    std::vector<ChildInterface<Module>> moduleInstances;
    auto configs(audioPolicyConverter.releaseModuleConfigs());
    for (std::pair<std::string, std::unique_ptr<Module::Configuration>>& configPair : *configs) {
        std::string name = configPair.first;
        if (auto instance = createModule(name, std::move(configPair.second), micInput, hotwordDsp);
            instance) {
            moduleInstances.push_back(std::move(instance));
        }
    }

    auto soundTrigger = ndk::SharedRefBase::make<SoundTrigger>(hotwordDsp);
    const std::string soundTriggerFqn =
            std::string().append(SoundTrigger::descriptor).append("/default");
    status = AServiceManager_addService(soundTrigger->asBinder().get(), soundTriggerFqn.c_str());
    if (status != STATUS_OK) {
        LOG(ERROR) << "failed to register service for \"" << soundTriggerFqn << "\"";
    }

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // should not reach
}
