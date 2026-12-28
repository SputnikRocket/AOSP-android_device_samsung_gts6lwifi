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
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include <aidl/android/hardware/security/keymint/Certificate.h>

#include "Conversions.h"

namespace gts6lwifi {

using CertificateChain = std::vector<keymint::Certificate>;

// The keys of this one tablet that attest others, and their certificates, as
// the factory left them. They are read, never written: they can't be made
// again.
class FactoryKeys {
  public:
    explicit FactoryKeys(std::string directory);

    // What the application needs of them to attest a key. Nothing if a file
    // is missing.
    std::optional<skeymast::Params> attestationParams() const;
    // The certificates from the leaf in the application's response on
    std::optional<CertificateChain> chain(const skeymast::Response& response) const;

  private:
    std::optional<skeymast::Bytes> read(const std::string& name) const;

    const std::string mDirectory;
};

// Signs data with a new key, given the parameters for begin()
using Signer = std::function<std::optional<skeymast::Bytes>(const skeymast::Params& params,
                                                            std::span<const uint8_t> data)>;

// Makes a certificate for a new key, without attestation. parameters are what
// it was asked for with and publicKey is its SubjectPublicKeyInfo. The key
// signs it if its parameters allow for that, otherwise it has no valid
// signature.
std::variant<CertificateChain, keymint::ErrorCode> makeCertificate(
        const KeyParameters& parameters, std::span<const uint8_t> publicKey, const Signer& sign);

}  // namespace gts6lwifi
