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

#define LOG_TAG "gts6lwifi-keymint"

#include "KeyMintDevice.h"

#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <iterator>
#include <utility>

#include <android-base/logging.h>
#include <hardware/keymaster_defs.h>

#include "KeyMintOperation.h"

namespace gts6lwifi {

using keymint::Algorithm;
using keymint::AttestationKey;
using keymint::BeginResult;
using keymint::Digest;
using keymint::EcCurve;
using keymint::ErrorCode;
using keymint::HardwareAuthToken;
using keymint::KeyCharacteristics;
using keymint::KeyCreationResult;
using keymint::KeyFormat;
using keymint::KeyParameter;
using keymint::KeyParameterValue;
using keymint::KeyPurpose;
using keymint::SecurityLevel;
using keymint::Tag;
using ndk::ScopedAStatus;
using skeymast::Bytes;
using skeymast::Param;
using skeymast::Params;
using skeymast::Request;
using skeymast::Response;

namespace {

// Who made a key is the first byte of its blob
enum class Maker : uint8_t {
    kApplication = 1,
    kSoftware = 2,
};

// Samsung's tag for the time that an operation starts at
constexpr uint32_t kTagOperationTime = KM_DATE | 800;

Bytes withMaker(Maker maker, std::span<const uint8_t> keyBlob) {
    Bytes blob;
    blob.reserve(keyBlob.size() + 1);
    blob.push_back(static_cast<uint8_t>(maker));
    blob.insert(blob.end(), keyBlob.begin(), keyBlob.end());
    return blob;
}

bool isMadeBy(Maker maker, const Bytes& blob) {
    return !blob.empty() && blob.front() == static_cast<uint8_t>(maker);
}

std::span<const uint8_t> withoutMaker(const Bytes& blob) {
    return std::span(blob).subspan(1);
}

Bytes softwareBlob(const Bytes& blob) {
    return Bytes(blob.begin() + 1, blob.end());
}

uint64_t now() {
    using std::chrono::duration_cast;
    using std::chrono::milliseconds;
    return static_cast<uint64_t>(
            duration_cast<milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                    .count());
}

bool contains(const KeyParameters& parameters, Tag tag) {
    return std::ranges::find(parameters, tag, &KeyParameter::tag) != parameters.end();
}

bool contains(const KeyParameters& parameters, const KeyParameter& parameter) {
    return std::ranges::find(parameters, parameter) != parameters.end();
}

bool isOtherMgfDigest(const KeyParameter& parameter) {
    return parameter.tag == Tag::RSA_OAEP_MGF_DIGEST &&
           parameter.value != KeyParameterValue::make<KeyParameterValue::digest>(Digest::SHA1);
}

// Whether the application can't make such a key
bool needsSoftware(const KeyParameters& parameters) {
    return contains(parameters, {Tag::PURPOSE, KeyParameterValue::make<
                                                       KeyParameterValue::keyPurpose>(
                                                       KeyPurpose::AGREE_KEY)}) ||
           contains(parameters, {Tag::PURPOSE, KeyParameterValue::make<
                                                       KeyParameterValue::keyPurpose>(
                                                       KeyPurpose::ATTEST_KEY)}) ||
           contains(parameters, {Tag::EC_CURVE, KeyParameterValue::make<KeyParameterValue::ecCurve>(
                                                        EcCurve::CURVE_25519)}) ||
           std::ranges::any_of(parameters, isOtherMgfDigest);
}

bool isAsymmetric(const KeyParameters& parameters) {
    return contains(parameters, {Tag::ALGORITHM, KeyParameterValue::make<
                                                         KeyParameterValue::algorithm>(
                                                         Algorithm::RSA)}) ||
           contains(parameters, {Tag::ALGORITHM, KeyParameterValue::make<
                                                         KeyParameterValue::algorithm>(
                                                         Algorithm::EC)});
}

bool isCertificateParameter(const KeyParameter& parameter) {
    switch (parameter.tag) {
        case Tag::CERTIFICATE_SERIAL:
        case Tag::CERTIFICATE_SUBJECT:
        case Tag::CERTIFICATE_NOT_BEFORE:
        case Tag::CERTIFICATE_NOT_AFTER:
            return true;
        default:
            return false;
    }
}

bool isAttestationParameter(const KeyParameter& parameter) {
    switch (parameter.tag) {
        case Tag::ATTESTATION_CHALLENGE:
        case Tag::ATTESTATION_APPLICATION_ID:
        case Tag::ATTESTATION_ID_BRAND:
        case Tag::ATTESTATION_ID_DEVICE:
        case Tag::ATTESTATION_ID_PRODUCT:
        case Tag::ATTESTATION_ID_SERIAL:
        case Tag::ATTESTATION_ID_IMEI:
        case Tag::ATTESTATION_ID_SECOND_IMEI:
        case Tag::ATTESTATION_ID_MEID:
        case Tag::ATTESTATION_ID_MANUFACTURER:
        case Tag::ATTESTATION_ID_MODEL:
        case Tag::DEVICE_UNIQUE_ATTESTATION:
            return true;
        default:
            return false;
    }
}

// What came with KeyMint, and Android's key store enforces by itself
bool isKeystoreParameter(const KeyParameter& parameter) {
    return parameter.tag == Tag::MAX_BOOT_LEVEL || parameter.tag == Tag::USAGE_COUNT_LIMIT;
}

bool isApplicationParameter(const KeyParameter& parameter) {
    return parameter.tag == Tag::APPLICATION_ID || parameter.tag == Tag::APPLICATION_DATA;
}

template <typename Predicate>
KeyParameters filter(const KeyParameters& parameters, Predicate predicate) {
    KeyParameters result;
    std::ranges::copy_if(parameters, std::back_inserter(result), predicate);
    return result;
}

// What the application is to know of a new key's parameters
Params creationParams(const KeyParameters& parameters) {
    Params params = toParams(filter(parameters, [](const KeyParameter& parameter) {
        return !isCertificateParameter(parameter) && !isAttestationParameter(parameter) &&
               !isKeystoreParameter(parameter) && parameter.tag != Tag::RSA_OAEP_MGF_DIGEST;
    }));
    if (!contains(parameters, Tag::CREATION_DATETIME)) {
        params.push_back(Param::of(KM_TAG_CREATION_DATETIME, now()));
    }
    return params;
}

// The attestation key for the software KeyMint, which made it: the
// application can't
ScopedAStatus toSoftware(std::optional<AttestationKey>* key) {
    if (!*key) return ScopedAStatus::ok();
    if (!isMadeBy(Maker::kSoftware, (*key)->keyBlob)) {
        return toStatus(ErrorCode::INCOMPATIBLE_PURPOSE);
    }
    (*key)->keyBlob = softwareBlob((*key)->keyBlob);
    return ScopedAStatus::ok();
}

ScopedAStatus fromSoftware(ScopedAStatus status, KeyCreationResult* result) {
    if (status.isOk()) result->keyBlob = withMaker(Maker::kSoftware, result->keyBlob);
    return status;
}

}  // namespace

KeyMintDevice::KeyMintDevice(std::shared_ptr<skeymast::Skeymast> app,
                             std::shared_ptr<keymint::IKeyMintDevice> software,
                             FactoryKeys factoryKeys)
    : mApp(std::move(app)),
      mSoftware(std::move(software)),
      mFactoryKeys(std::move(factoryKeys)) {}

ScopedAStatus KeyMintDevice::getHardwareInfo(keymint::KeyMintHardwareInfo* info) {
    info->versionNumber = 1;
    info->securityLevel = SecurityLevel::TRUSTED_ENVIRONMENT;
    info->keyMintName = "SkeymastKeyMintDevice";
    info->keyMintAuthorName = "SputnikRocket";
    // It has the clock itself
    info->timestampTokenRequired = false;
    return ScopedAStatus::ok();
}

ScopedAStatus KeyMintDevice::addRngEntropy(const std::vector<uint8_t>& data) {
    // As KeyMint's interface has it
    static constexpr size_t kMaxEntropy = 2048;
    if (data.size() > kMaxEntropy) return toStatus(ErrorCode::INVALID_INPUT_LENGTH);
    if (data.empty()) return ScopedAStatus::ok();

    ScopedAStatus status = mSoftware->addRngEntropy(data);
    if (!status.isOk()) return status;
    return toStatus(mApp->call({.command = skeymast::kAddEntropy, .bin0 = data}));
}

ScopedAStatus KeyMintDevice::generateKey(const KeyParameters& parameters,
                                         const std::optional<AttestationKey>& attestationKey,
                                         KeyCreationResult* result) {
    if (attestationKey || needsSoftware(parameters)) {
        std::optional<AttestationKey> softwareKey = attestationKey;
        ScopedAStatus status = toSoftware(&softwareKey);
        if (!status.isOk()) return status;
        return fromSoftware(mSoftware->generateKey(parameters, softwareKey, result), result);
    }
    // The application would take the key without it, and use it later as well
    if (contains(parameters, Tag::EARLY_BOOT_ONLY)) return toStatus(ErrorCode::UNSUPPORTED_TAG);

    return createResult(mApp->call({
                                .command = skeymast::kGenerateKey,
                                .params = creationParams(parameters),
                        }),
                        parameters, result);
}

ScopedAStatus KeyMintDevice::importKey(const KeyParameters& parameters, KeyFormat format,
                                       const std::vector<uint8_t>& data,
                                       const std::optional<AttestationKey>& attestationKey,
                                       KeyCreationResult* result) {
    if (attestationKey || needsSoftware(parameters)) {
        std::optional<AttestationKey> softwareKey = attestationKey;
        ScopedAStatus status = toSoftware(&softwareKey);
        if (!status.isOk()) return status;
        return fromSoftware(mSoftware->importKey(parameters, format, data, softwareKey, result),
                            result);
    }
    if (contains(parameters, Tag::EARLY_BOOT_ONLY)) return toStatus(ErrorCode::UNSUPPORTED_TAG);

    return createResult(mApp->call({
                                .command = skeymast::kImportKey,
                                .int0 = static_cast<uint32_t>(format),
                                .bin0 = data,
                                .params = creationParams(parameters),
                        }),
                        parameters, result);
}

ScopedAStatus KeyMintDevice::importWrappedKey(const std::vector<uint8_t>& wrappedKey,
                                              const std::vector<uint8_t>& wrappingKeyBlob,
                                              const std::vector<uint8_t>& maskingKey,
                                              const KeyParameters& unwrappingParameters,
                                              int64_t passwordSid, int64_t biometricSid,
                                              KeyCreationResult* result) {
    if (isMadeBy(Maker::kSoftware, wrappingKeyBlob)) {
        return fromSoftware(
                mSoftware->importWrappedKey(wrappedKey, softwareBlob(wrappingKeyBlob), maskingKey,
                                            unwrappingParameters, passwordSid, biometricSid,
                                            result),
                result);
    }
    if (!isMadeBy(Maker::kApplication, wrappingKeyBlob)) {
        return toStatus(ErrorCode::INVALID_KEY_BLOB);
    }
    if (std::ranges::any_of(unwrappingParameters, isOtherMgfDigest)) {
        return toStatus(ErrorCode::INCOMPATIBLE_MGF_DIGEST);
    }

    const std::optional<Response> response = mApp->call({
            .command = skeymast::kImportWrappedKey,
            .long0 = static_cast<uint64_t>(passwordSid),
            .long1 = static_cast<uint64_t>(biometricSid),
            .bin0 = wrappedKey,
            .bin1 = maskingKey,
            .key = withoutMaker(wrappingKeyBlob),
            .params = creationParams(unwrappingParameters),
    });
    if (!response || response->error) return toStatus(response);

    // The parameters are inside of the wrapped key. There is no room among
    // them for the certificate's dates, which are the widest then.
    KeyParameters parameters = toKeyParameters(response->params);
    parameters.push_back(
            {Tag::CERTIFICATE_NOT_BEFORE, KeyParameterValue::make<KeyParameterValue::dateTime>(0)});
    parameters.push_back({Tag::CERTIFICATE_NOT_AFTER,
                          KeyParameterValue::make<KeyParameterValue::dateTime>(
                                  INT64_C(253402300799000))});  // 9999-12-31 23:59:59
    return createResult(response, parameters, result);
}

ScopedAStatus KeyMintDevice::createResult(const std::optional<Response>& response,
                                          const KeyParameters& parameters,
                                          KeyCreationResult* result) {
    if (!response || response->error) return toStatus(response);

    CertificateChain chain;
    if (isAsymmetric(parameters)) {
        ScopedAStatus status = contains(parameters, Tag::ATTESTATION_CHALLENGE)
                                       ? attest(response->bin1, parameters, &chain)
                                       : certify(response->bin1, parameters, &chain);
        if (!status.isOk()) return status;
    }

    result->keyBlob = withMaker(Maker::kApplication, response->bin1);
    result->certificateChain = std::move(chain);
    result->keyCharacteristics = toCharacteristics(response->params);

    KeyParameters byKeystore = filter(parameters, isKeystoreParameter);
    if (!byKeystore.empty()) {
        auto entry = std::ranges::find(result->keyCharacteristics, SecurityLevel::KEYSTORE,
                                       &KeyCharacteristics::securityLevel);
        if (entry == result->keyCharacteristics.end()) {
            result->keyCharacteristics.push_back({SecurityLevel::KEYSTORE, std::move(byKeystore)});
        } else {
            std::ranges::move(byKeystore, std::back_inserter(entry->authorizations));
        }
    }
    return ScopedAStatus::ok();
}

ScopedAStatus KeyMintDevice::attest(std::span<const uint8_t> keyBlob,
                                    const KeyParameters& parameters, CertificateChain* chain) {
    if (!contains(parameters, Tag::ATTESTATION_APPLICATION_ID)) {
        return toStatus(ErrorCode::ATTESTATION_APPLICATION_ID_MISSING);
    }
    std::optional<Params> factoryParams = mFactoryKeys.attestationParams();
    if (!factoryParams) return toStatus(ErrorCode::ATTESTATION_KEYS_NOT_PROVISIONED);

    Params params = toParams(filter(parameters, [](const KeyParameter& parameter) {
        return isAttestationParameter(parameter) || isApplicationParameter(parameter);
    }));
    std::ranges::move(*factoryParams, std::back_inserter(params));
    const std::optional<Response> response = mApp->call({
            .command = skeymast::kAttestKey,
            .key = keyBlob,
            .params = std::move(params),
    });
    if (!response || response->error) return toStatus(response);

    std::optional<CertificateChain> made = mFactoryKeys.chain(*response);
    if (!made) return toStatus(ErrorCode::ATTESTATION_KEYS_NOT_PROVISIONED);
    *chain = std::move(*made);
    return ScopedAStatus::ok();
}

ScopedAStatus KeyMintDevice::certify(std::span<const uint8_t> keyBlob,
                                     const KeyParameters& parameters, CertificateChain* chain) {
    const std::optional<Response> response = mApp->call({
            .command = skeymast::kExportKey,
            .int0 = static_cast<uint32_t>(KeyFormat::X509),
            .key = keyBlob,
            .params = toParams(filter(parameters, isApplicationParameter)),
    });
    if (!response || response->error) return toStatus(response);

    auto made = makeCertificate(
            parameters, response->bin0,
            [&](const Params& params, std::span<const uint8_t> data) {
                return sign(keyBlob, params, data);
            });
    if (const ErrorCode* error = std::get_if<ErrorCode>(&made)) return toStatus(*error);
    *chain = std::get<CertificateChain>(std::move(made));
    return ScopedAStatus::ok();
}

std::optional<Bytes> KeyMintDevice::sign(std::span<const uint8_t> keyBlob, Params params,
                                         std::span<const uint8_t> data) {
    params.push_back(Param::of(kTagOperationTime, now()));
    const std::optional<Response> begun = mApp->call({
            .command = skeymast::kBegin,
            .int0 = static_cast<uint32_t>(KeyPurpose::SIGN),
            .key = keyBlob,
            .params = std::move(params),
    });
    if (!begun || begun->error) return std::nullopt;

    std::optional<Response> finished = mApp->call({
            .command = skeymast::kFinish,
            .long0 = begun->long0,
            .bin0 = data,
    });
    if (!finished || finished->error) return std::nullopt;
    return std::move(finished->bin0);
}

ScopedAStatus KeyMintDevice::upgradeKey(const std::vector<uint8_t>& keyBlob,
                                        const KeyParameters& parameters,
                                        std::vector<uint8_t>* upgradedKeyBlob) {
    if (isMadeBy(Maker::kSoftware, keyBlob)) {
        ScopedAStatus status =
                mSoftware->upgradeKey(softwareBlob(keyBlob), parameters, upgradedKeyBlob);
        if (status.isOk() && !upgradedKeyBlob->empty()) {
            *upgradedKeyBlob = withMaker(Maker::kSoftware, *upgradedKeyBlob);
        }
        return status;
    }
    if (!isMadeBy(Maker::kApplication, keyBlob)) return toStatus(ErrorCode::INVALID_KEY_BLOB);

    const std::optional<Response> response = mApp->call({
            .command = skeymast::kUpgradeKey,
            .int0 = 1,
            .key = withoutMaker(keyBlob),
            .params = toParams(parameters),
    });
    if (!response || response->error) return toStatus(response);
    // An empty one says that there was nothing to upgrade
    upgradedKeyBlob->clear();
    if (!response->bin1.empty()) {
        *upgradedKeyBlob = withMaker(Maker::kApplication, response->bin1);
    }
    return ScopedAStatus::ok();
}

ScopedAStatus KeyMintDevice::deleteKey(const std::vector<uint8_t>& keyBlob) {
    // The application keeps nothing of its keys
    if (isMadeBy(Maker::kSoftware, keyBlob)) return mSoftware->deleteKey(softwareBlob(keyBlob));
    return ScopedAStatus::ok();
}

ScopedAStatus KeyMintDevice::deleteAllKeys() {
    return mSoftware->deleteAllKeys();
}

ScopedAStatus KeyMintDevice::destroyAttestationIds() {
    return toStatus(ErrorCode::UNIMPLEMENTED);
}

ScopedAStatus KeyMintDevice::begin(KeyPurpose purpose, const std::vector<uint8_t>& keyBlob,
                                   const KeyParameters& parameters,
                                   const std::optional<HardwareAuthToken>& authToken,
                                   BeginResult* result) {
    if (isMadeBy(Maker::kSoftware, keyBlob)) {
        return mSoftware->begin(purpose, softwareBlob(keyBlob), parameters, authToken, result);
    }
    if (!isMadeBy(Maker::kApplication, keyBlob)) return toStatus(ErrorCode::INVALID_KEY_BLOB);
    if (std::ranges::any_of(parameters, isOtherMgfDigest)) {
        return toStatus(ErrorCode::INCOMPATIBLE_MGF_DIGEST);
    }

    Params params = toParams(filter(parameters, [](const KeyParameter& parameter) {
        return parameter.tag != Tag::RSA_OAEP_MGF_DIGEST;
    }));
    params.push_back(Param::of(kTagOperationTime, now()));
    if (authToken) params.push_back(Param::of(KM_TAG_AUTH_TOKEN, toBytes(*authToken)));

    const std::optional<Response> response = mApp->call({
            .command = skeymast::kBegin,
            .int0 = static_cast<uint32_t>(purpose),
            .key = withoutMaker(keyBlob),
            .params = std::move(params),
    });
    if (!response || response->error) return toStatus(response);

    // A token for a single operation is made for its handle
    result->challenge = static_cast<int64_t>(response->long0);
    result->params = toKeyParameters(response->params);
    result->operation = ndk::SharedRefBase::make<KeyMintOperation>(mApp, response->long0);
    return ScopedAStatus::ok();
}

// Deprecated, and never called
ScopedAStatus KeyMintDevice::deviceLocked(bool,
                                          const std::optional<secureclock::TimeStampToken>&) {
    return toStatus(ErrorCode::UNIMPLEMENTED);
}

ScopedAStatus KeyMintDevice::earlyBootEnded() {
    return mSoftware->earlyBootEnded();
}

ScopedAStatus KeyMintDevice::convertStorageKeyToEphemeral(const std::vector<uint8_t>&,
                                                          std::vector<uint8_t>*) {
    return toStatus(ErrorCode::UNIMPLEMENTED);
}

ScopedAStatus KeyMintDevice::getKeyCharacteristics(
        const std::vector<uint8_t>& keyBlob, const std::vector<uint8_t>& appId,
        const std::vector<uint8_t>& appData, std::vector<KeyCharacteristics>* characteristics) {
    if (isMadeBy(Maker::kSoftware, keyBlob)) {
        return mSoftware->getKeyCharacteristics(softwareBlob(keyBlob), appId, appData,
                                                characteristics);
    }
    if (!isMadeBy(Maker::kApplication, keyBlob)) return toStatus(ErrorCode::INVALID_KEY_BLOB);

    Params params;
    if (!appId.empty()) params.push_back(Param::of(KM_TAG_APPLICATION_ID, appId));
    if (!appData.empty()) params.push_back(Param::of(KM_TAG_APPLICATION_DATA, appData));
    const std::optional<Response> response = mApp->call({
            .command = skeymast::kGetCharacteristics,
            .key = withoutMaker(keyBlob),
            .params = std::move(params),
    });
    if (!response || response->error) return toStatus(response);
    *characteristics = toCharacteristics(response->params);
    // What the application doesn't enforce isn't for this call to tell
    std::erase_if(*characteristics, [](const KeyCharacteristics& entry) {
        return entry.securityLevel == SecurityLevel::KEYSTORE;
    });
    return ScopedAStatus::ok();
}

// Only a StrongBox gets the root of trust from another KeyMint, and there is
// none
ScopedAStatus KeyMintDevice::getRootOfTrustChallenge(std::array<uint8_t, 16>*) {
    return toStatus(ErrorCode::UNIMPLEMENTED);
}

ScopedAStatus KeyMintDevice::getRootOfTrust(const std::array<uint8_t, 16>&,
                                            std::vector<uint8_t>*) {
    return toStatus(ErrorCode::UNIMPLEMENTED);
}

ScopedAStatus KeyMintDevice::sendRootOfTrust(const std::vector<uint8_t>&) {
    return toStatus(ErrorCode::UNIMPLEMENTED);
}

ScopedAStatus KeyMintDevice::setAdditionalAttestationInfo(const KeyParameters& info) {
    // The application's attestations have no field for it
    return mSoftware->setAdditionalAttestationInfo(info);
}

}  // namespace gts6lwifi
