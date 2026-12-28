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

#include <aidl/android/hardware/security/keymint/BnKeyMintDevice.h>

#include "Certificates.h"
#include "Conversions.h"
#include "Skeymast.h"

namespace gts6lwifi {

// KeyMint on Samsung's application, which is a keymaster 4 one. Keys that it
// can't make (key agreement, attest keys, Curve 25519 and RSA-OAEP with other
// digests than SHA-1 for its mask) are made by the software KeyMint, and say
// so: their characteristics are software enforced.
class KeyMintDevice : public keymint::BnKeyMintDevice {
  public:
    KeyMintDevice(std::shared_ptr<skeymast::Skeymast> app,
                  std::shared_ptr<keymint::IKeyMintDevice> software, FactoryKeys factoryKeys);

    ndk::ScopedAStatus getHardwareInfo(keymint::KeyMintHardwareInfo* info) override;
    ndk::ScopedAStatus addRngEntropy(const std::vector<uint8_t>& data) override;
    ndk::ScopedAStatus generateKey(const KeyParameters& parameters,
                                   const std::optional<keymint::AttestationKey>& attestationKey,
                                   keymint::KeyCreationResult* result) override;
    ndk::ScopedAStatus importKey(const KeyParameters& parameters, keymint::KeyFormat format,
                                 const std::vector<uint8_t>& data,
                                 const std::optional<keymint::AttestationKey>& attestationKey,
                                 keymint::KeyCreationResult* result) override;
    ndk::ScopedAStatus importWrappedKey(const std::vector<uint8_t>& wrappedKey,
                                        const std::vector<uint8_t>& wrappingKeyBlob,
                                        const std::vector<uint8_t>& maskingKey,
                                        const KeyParameters& unwrappingParameters,
                                        int64_t passwordSid, int64_t biometricSid,
                                        keymint::KeyCreationResult* result) override;
    ndk::ScopedAStatus upgradeKey(const std::vector<uint8_t>& keyBlob,
                                  const KeyParameters& parameters,
                                  std::vector<uint8_t>* upgradedKeyBlob) override;
    ndk::ScopedAStatus deleteKey(const std::vector<uint8_t>& keyBlob) override;
    ndk::ScopedAStatus deleteAllKeys() override;
    ndk::ScopedAStatus destroyAttestationIds() override;
    ndk::ScopedAStatus begin(keymint::KeyPurpose purpose, const std::vector<uint8_t>& keyBlob,
                             const KeyParameters& parameters,
                             const std::optional<keymint::HardwareAuthToken>& authToken,
                             keymint::BeginResult* result) override;
    ndk::ScopedAStatus deviceLocked(
            bool passwordOnly,
            const std::optional<secureclock::TimeStampToken>& timeStampToken) override;
    ndk::ScopedAStatus earlyBootEnded() override;
    ndk::ScopedAStatus convertStorageKeyToEphemeral(const std::vector<uint8_t>& storageKeyBlob,
                                                    std::vector<uint8_t>* ephemeralKey) override;
    ndk::ScopedAStatus getKeyCharacteristics(
            const std::vector<uint8_t>& keyBlob, const std::vector<uint8_t>& appId,
            const std::vector<uint8_t>& appData,
            std::vector<keymint::KeyCharacteristics>* characteristics) override;
    ndk::ScopedAStatus getRootOfTrustChallenge(std::array<uint8_t, 16>* challenge) override;
    ndk::ScopedAStatus getRootOfTrust(const std::array<uint8_t, 16>& challenge,
                                      std::vector<uint8_t>* rootOfTrust) override;
    ndk::ScopedAStatus sendRootOfTrust(const std::vector<uint8_t>& rootOfTrust) override;
    ndk::ScopedAStatus setAdditionalAttestationInfo(const KeyParameters& info) override;

  private:
    // Turns the application's response to a new key into the result, with the
    // certificates of an asymmetric one
    ndk::ScopedAStatus createResult(const std::optional<skeymast::Response>& response,
                                    const KeyParameters& parameters,
                                    keymint::KeyCreationResult* result);
    ndk::ScopedAStatus attest(std::span<const uint8_t> keyBlob, const KeyParameters& parameters,
                              CertificateChain* chain);
    ndk::ScopedAStatus certify(std::span<const uint8_t> keyBlob, const KeyParameters& parameters,
                               CertificateChain* chain);
    std::optional<skeymast::Bytes> sign(std::span<const uint8_t> keyBlob, skeymast::Params params,
                                        std::span<const uint8_t> data);

    const std::shared_ptr<skeymast::Skeymast> mApp;
    const std::shared_ptr<keymint::IKeyMintDevice> mSoftware;
    const FactoryKeys mFactoryKeys;
};

}  // namespace gts6lwifi
