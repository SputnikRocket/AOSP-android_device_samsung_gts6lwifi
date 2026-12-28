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

#include <cstring>
#include <map>
#include <memory>
#include <string>

#include <aidl/android/hardware/security/keymint/BnKeyMintDevice.h>
#include <android-base/file.h>
#include <endian.h>
#include <gtest/gtest.h>
#include <hardware/hw_auth_token.h>
#include <hardware/keymaster_defs.h>
#include <openssl/bytestring.h>
#include <openssl/ec_key.h>
#include <openssl/evp.h>
#include <openssl/mem.h>
#include <openssl/nid.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

#include "FakeSkeymast.h"
#include "Gatekeeper.h"
#include "KeyMintDevice.h"
#include "SharedSecret.h"

namespace gts6lwifi {
namespace {

using namespace keymint;
using ndk::ScopedAStatus;
using skeymast::Bytes;
using skeymast::FakeSkeymast;
using skeymast::Param;
using skeymast::Params;
using skeymast::ReceivedRequest;
using skeymast::Response;
using Value = KeyParameterValue;

const Bytes kHardwareKey = {0xaa, 0xbb};
const Bytes kSoftwareKey = {0xcc};

KeyParameter purpose(KeyPurpose value) {
    return {Tag::PURPOSE, Value::make<Value::keyPurpose>(value)};
}
KeyParameter algorithm(Algorithm value) {
    return {Tag::ALGORITHM, Value::make<Value::algorithm>(value)};
}
KeyParameter digest(Digest value, Tag tag = Tag::DIGEST) {
    return {tag, Value::make<Value::digest>(value)};
}
KeyParameter padding(PaddingMode value) {
    return {Tag::PADDING, Value::make<Value::paddingMode>(value)};
}
KeyParameter integer(Tag tag, int32_t value) {
    return {tag, Value::make<Value::integer>(value)};
}
KeyParameter date(Tag tag, int64_t value) {
    return {tag, Value::make<Value::dateTime>(value)};
}
KeyParameter blob(Tag tag, Bytes value) {
    return {tag, Value::make<Value::blob>(std::move(value))};
}
KeyParameter flag(Tag tag) {
    return {tag, Value::make<Value::boolValue>(true)};
}

KeyParameters withCertificate(KeyParameters parameters) {
    parameters.push_back(date(Tag::CERTIFICATE_NOT_BEFORE, 1'000'000));
    parameters.push_back(date(Tag::CERTIFICATE_NOT_AFTER, 2'000'000'000'000));
    return parameters;
}

int32_t errorOf(const ScopedAStatus& status) {
    return status.isOk() ? 0 : status.getServiceSpecificError();
}

HardwareAuthToken authToken() {
    HardwareAuthToken token;
    token.challenge = 0x1122334455667788;
    token.userId = 5;
    token.authenticatorId = 6;
    token.authenticatorType = HardwareAuthenticatorType::PASSWORD;
    token.timestamp.milliSeconds = 1000;
    token.mac = Bytes(32, 0x77);
    return token;
}

// The software KeyMint: only says that it was asked
class FakeSoftware : public IKeyMintDeviceDefault {
  public:
    ScopedAStatus generateKey(const KeyParameters&, const std::optional<AttestationKey>& key,
                              KeyCreationResult* result) override {
        generated++;
        attestationKey = key;
        result->keyBlob = kSoftwareKey;
        result->keyCharacteristics = {{SecurityLevel::SOFTWARE, {}}};
        return ScopedAStatus::ok();
    }
    ScopedAStatus begin(KeyPurpose, const Bytes& keyBlob, const KeyParameters&,
                        const std::optional<HardwareAuthToken>&, BeginResult*) override {
        begunWith = keyBlob;
        return ScopedAStatus::ok();
    }
    ScopedAStatus addRngEntropy(const Bytes&) override { return ScopedAStatus::ok(); }

    int generated = 0;
    std::optional<AttestationKey> attestationKey;
    Bytes begunWith;
};

class KeyMintTest : public ::testing::Test {
  protected:
    void SetUp() override {
        software = ndk::SharedRefBase::make<FakeSoftware>();
        device = ndk::SharedRefBase::make<KeyMintDevice>(app.client(), software,
                                                         FactoryKeys(factory.path));
    }

    // Creating a key gives it back with these characteristics
    void expectNewKey(Params characteristics) {
        const auto handler = [=](const ReceivedRequest&) {
            Response response;
            response.bin1 = kHardwareKey;
            response.params = characteristics;
            return response;
        };
        app.handle(skeymast::kGenerateKey, handler);
        app.handle(skeymast::kImportKey, handler);
        app.handle(skeymast::kImportWrappedKey, handler);
    }

    // The new key is this one, and signs
    void expectKeyPair(EVP_PKEY* key) {
        app.handle(skeymast::kExportKey, [=](const ReceivedRequest& request) {
            EXPECT_EQ(request.key, kHardwareKey);
            EXPECT_EQ(request.int0, 0u);  // X.509
            bssl::ScopedCBB cbb;
            uint8_t* der;
            size_t size;
            EXPECT_TRUE(CBB_init(cbb.get(), 0));
            EXPECT_TRUE(EVP_marshal_public_key(cbb.get(), key));
            EXPECT_TRUE(CBB_finish(cbb.get(), &der, &size));
            bssl::UniquePtr<uint8_t> owner(der);
            Response response;
            response.bin0.assign(der, der + size);
            return response;
        });
        app.handle(skeymast::kBegin, [=, this](const ReceivedRequest& request) {
            EXPECT_EQ(request.int0, static_cast<uint64_t>(KM_PURPOSE_SIGN));
            signingParams = request.params;
            Response response;
            response.long0 = 0xfeed;
            return response;
        });
        app.handle(skeymast::kFinish, [=, this](const ReceivedRequest& request) {
            EXPECT_EQ(request.long0, 0xfeedu);
            Response response;
            response.bin0 = sign(key, *request.bin0);
            return response;
        });
    }

    Bytes sign(EVP_PKEY* key, const Bytes& data) {
        const auto has = [&](uint32_t tag, uint64_t value) {
            return std::ranges::find(signingParams, Param::of(tag, value)) != signingParams.end();
        };
        const EVP_MD* md = has(KM_TAG_DIGEST, KM_DIGEST_SHA_2_256)   ? EVP_sha256()
                           : has(KM_TAG_DIGEST, KM_DIGEST_SHA_2_384) ? EVP_sha384()
                                                                     : EVP_sha512();
        bssl::ScopedEVP_MD_CTX context;
        EVP_PKEY_CTX* pkey;
        EXPECT_TRUE(EVP_DigestSignInit(context.get(), &pkey, md, nullptr, key));
        if (has(KM_TAG_PADDING, KM_PAD_RSA_PSS)) {
            EXPECT_TRUE(EVP_PKEY_CTX_set_rsa_padding(pkey, RSA_PKCS1_PSS_PADDING));
            EXPECT_TRUE(EVP_PKEY_CTX_set_rsa_pss_saltlen(pkey, -1));
        }
        size_t size = 0;
        EXPECT_TRUE(
                EVP_DigestSign(context.get(), nullptr, &size, data.data(), data.size()));
        Bytes signature(size);
        EXPECT_TRUE(EVP_DigestSign(context.get(), signature.data(), &size, data.data(),
                                   data.size()));
        signature.resize(size);
        return signature;
    }

    static bssl::UniquePtr<EVP_PKEY> newRsaKey() {
        bssl::UniquePtr<RSA> rsa(RSA_new());
        bssl::UniquePtr<BIGNUM> exponent(BN_new());
        EXPECT_TRUE(BN_set_word(exponent.get(), RSA_F4));
        EXPECT_TRUE(RSA_generate_key_ex(rsa.get(), 2048, exponent.get(), nullptr));
        bssl::UniquePtr<EVP_PKEY> key(EVP_PKEY_new());
        EXPECT_TRUE(EVP_PKEY_set1_RSA(key.get(), rsa.get()));
        return key;
    }
    static bssl::UniquePtr<EVP_PKEY> newEcKey() {
        bssl::UniquePtr<EC_KEY> ec(EC_KEY_new_by_curve_name(NID_X9_62_prime256v1));
        EXPECT_TRUE(EC_KEY_generate_key(ec.get()));
        bssl::UniquePtr<EVP_PKEY> key(EVP_PKEY_new());
        EXPECT_TRUE(EVP_PKEY_set1_EC_KEY(key.get(), ec.get()));
        return key;
    }

    static bssl::UniquePtr<X509> parse(const Certificate& certificate) {
        const uint8_t* der = certificate.encodedCertificate.data();
        return bssl::UniquePtr<X509>(d2i_X509(
                nullptr, &der, static_cast<long>(certificate.encodedCertificate.size())));
    }

    TemporaryDir factory;
    FakeSkeymast app;
    std::shared_ptr<FakeSoftware> software;
    std::shared_ptr<KeyMintDevice> device;
    Params signingParams;
};

TEST_F(KeyMintTest, ConfiguresTheApplicationFirst) {
    app.handle(skeymast::kAddEntropy, [](const auto&) { return Response(); });
    ASSERT_TRUE(device->addRngEntropy({1, 2, 3}).isOk());
    ASSERT_EQ(app.requests().size(), 2u);
    const ReceivedRequest& configure = app.requests()[0];
    EXPECT_EQ(configure.command, 0xfu);
    EXPECT_EQ(configure.bin0, Bytes({'u', 's', 'e', 'r'}));
    ASSERT_EQ(configure.params.size(), 6u);
    for (uint32_t tag : {0x300002c1, 0x30000325}) EXPECT_EQ(configure.find(tag)->number, 170000u);
    for (uint32_t tag : {0x300002c2, 0x30000326}) EXPECT_EQ(configure.find(tag)->number, 202612u);
    for (uint32_t tag : {0x300002ce, 0x30000332}) {
        EXPECT_EQ(configure.find(tag)->number, 20261205u);
    }
    EXPECT_EQ(app.requests()[1].bin0, Bytes({1, 2, 3}));
}

TEST_F(KeyMintTest, OpensTheApplicationAnew) {
    app.handle(skeymast::kAddEntropy, [](const auto&) { return Response(); });
    ASSERT_TRUE(device->addRngEntropy({1}).isOk());
    app.setLoaded(false);
    EXPECT_EQ(errorOf(device->addRngEntropy({1})), KM_ERROR_SECURE_HW_COMMUNICATION_FAILED);
    EXPECT_EQ(errorOf(device->addRngEntropy({1})), KM_ERROR_SECURE_HW_COMMUNICATION_FAILED);
    app.setLoaded(true);
    EXPECT_TRUE(device->addRngEntropy({1}).isOk());
    EXPECT_EQ(app.requests(skeymast::kConfigure).size(), 2u);
}

TEST_F(KeyMintTest, KnowsSamsungsErrors) {
    app.handle(skeymast::kGenerateKey, [](const auto&) {
        Response response;
        response.error = KM_ERROR_UNSUPPORTED_KEY_SIZE;
        return response;
    });
    KeyCreationResult result;
    const KeyParameters aes = {algorithm(Algorithm::AES)};
    EXPECT_EQ(errorOf(device->generateKey(aes, std::nullopt, &result)),
              KM_ERROR_UNSUPPORTED_KEY_SIZE);
    app.handle(skeymast::kGenerateKey, [](const auto&) {
        Response response;
        response.error = -920;
        return response;
    });
    EXPECT_EQ(errorOf(device->generateKey(aes, std::nullopt, &result)), KM_ERROR_UNKNOWN_ERROR);
}

TEST_F(KeyMintTest, GeneratesASymmetricKey) {
    expectNewKey({
            Param::of(KM_TAG_ALGORITHM, KM_ALGORITHM_AES),
            Param::of(KM_TAG_KEY_SIZE, 256),
            Param::of(KM_TAG_OS_VERSION, 170000),
            Param::of(KM_TAG_CREATION_DATETIME, 7),
            Param::of(KM_TAG_APPLICATION_ID, Bytes{1}),
            Param::of(KM_BYTES | 5010, Bytes{2}),
            Param::of(KM_ENUM | 301, uint64_t{0}),
    });
    KeyCreationResult result;
    ASSERT_TRUE(device->generateKey({algorithm(Algorithm::AES), integer(Tag::KEY_SIZE, 256),
                                     integer(Tag::MAX_BOOT_LEVEL, 30),
                                     blob(Tag::ATTESTATION_CHALLENGE, {1})},
                                    std::nullopt, &result)
                        .isOk());

    EXPECT_EQ(result.keyBlob, Bytes({1, 0xaa, 0xbb}));
    EXPECT_TRUE(result.certificateChain.empty());
    ASSERT_EQ(result.keyCharacteristics.size(), 2u);
    EXPECT_EQ(result.keyCharacteristics[0].securityLevel, SecurityLevel::TRUSTED_ENVIRONMENT);
    EXPECT_EQ(result.keyCharacteristics[0].authorizations,
              KeyParameters({algorithm(Algorithm::AES), integer(Tag::KEY_SIZE, 256),
                             integer(Tag::OS_VERSION, 170000)}));
    EXPECT_EQ(result.keyCharacteristics[1].securityLevel, SecurityLevel::KEYSTORE);
    EXPECT_EQ(result.keyCharacteristics[1].authorizations,
              KeyParameters({date(Tag::CREATION_DATETIME, 7), integer(Tag::MAX_BOOT_LEVEL, 30)}));

    // The application only gets what it knows
    const ReceivedRequest request = app.requests(skeymast::kGenerateKey).at(0);
    EXPECT_EQ(request.params.size(), 3u);
    EXPECT_NE(request.find(KM_TAG_ALGORITHM), nullptr);
    EXPECT_NE(request.find(KM_TAG_KEY_SIZE), nullptr);
    EXPECT_NE(request.find(KM_TAG_CREATION_DATETIME), nullptr);
}

TEST_F(KeyMintTest, KeysSignTheirCertificates) {
    struct Case {
        const char* name;
        Algorithm algorithm;
        Digest digest;
        PaddingMode padding;
        int signatureNid;
    };
    const Case cases[] = {
            {"EC", Algorithm::EC, Digest::SHA_2_256, PaddingMode::NONE, NID_ecdsa_with_SHA256},
            {"EC, SHA-512", Algorithm::EC, Digest::SHA_2_512, PaddingMode::NONE,
             NID_ecdsa_with_SHA512},
            {"RSA PKCS#1", Algorithm::RSA, Digest::SHA_2_384, PaddingMode::RSA_PKCS1_1_5_SIGN,
             NID_sha384WithRSAEncryption},
            {"RSA PSS", Algorithm::RSA, Digest::SHA_2_256, PaddingMode::RSA_PSS, NID_rsassaPss},
    };
    for (const Case& test : cases) {
        SCOPED_TRACE(test.name);
        const bssl::UniquePtr<EVP_PKEY> key =
                test.algorithm == Algorithm::EC ? newEcKey() : newRsaKey();
        expectNewKey({Param::of(KM_TAG_PURPOSE, KM_PURPOSE_SIGN)});
        expectKeyPair(key.get());

        KeyCreationResult result;
        ASSERT_TRUE(device->generateKey(withCertificate(
                                                {algorithm(test.algorithm),
                                                 purpose(KeyPurpose::SIGN), digest(test.digest),
                                                 padding(test.padding), flag(Tag::NO_AUTH_REQUIRED),
                                                 blob(Tag::CERTIFICATE_SERIAL, {0x12, 0x34}),
                                                 blob(Tag::APPLICATION_ID, {9})}),
                                        std::nullopt, &result)
                            .isOk());
        ASSERT_EQ(result.certificateChain.size(), 1u);
        const bssl::UniquePtr<X509> certificate = parse(result.certificateChain[0]);
        ASSERT_NE(certificate, nullptr);
        EXPECT_EQ(X509_get_signature_nid(certificate.get()), test.signatureNid);
        EXPECT_TRUE(X509_verify(certificate.get(), key.get()));
        EXPECT_EQ(ASN1_INTEGER_get(X509_get0_serialNumber(certificate.get())), 0x1234);
        EXPECT_EQ(X509_get_key_usage(certificate.get()), uint32_t{X509v3_KU_DIGITAL_SIGNATURE});
        // The key only works with it
        EXPECT_NE(std::ranges::find(signingParams, Param::of(KM_TAG_APPLICATION_ID, Bytes{9})),
                  signingParams.end());
    }
}

TEST_F(KeyMintTest, CertifiesKeysThatCantSign) {
    const bssl::UniquePtr<EVP_PKEY> key = newRsaKey();
    expectNewKey({});
    expectKeyPair(key.get());
    const KeyParameters decrypt = {algorithm(Algorithm::RSA), purpose(KeyPurpose::DECRYPT),
                                   flag(Tag::NO_AUTH_REQUIRED)};
    const KeyParameters withAuth = {algorithm(Algorithm::RSA), purpose(KeyPurpose::SIGN),
                                    digest(Digest::SHA_2_256),
                                    padding(PaddingMode::RSA_PKCS1_1_5_SIGN)};
    for (const KeyParameters& parameters : {decrypt, withAuth}) {
        KeyCreationResult result;
        ASSERT_TRUE(
                device->generateKey(withCertificate(parameters), std::nullopt, &result).isOk());
        ASSERT_EQ(result.certificateChain.size(), 1u);
        const bssl::UniquePtr<X509> certificate = parse(result.certificateChain[0]);
        ASSERT_NE(certificate, nullptr);
        EXPECT_FALSE(X509_verify(certificate.get(), key.get()));
    }
    EXPECT_TRUE(app.requests(skeymast::kBegin).empty());
}

TEST_F(KeyMintTest, AsksForTheCertificatesDates) {
    expectNewKey({});
    const bssl::UniquePtr<EVP_PKEY> key = newEcKey();
    expectKeyPair(key.get());
    KeyCreationResult result;
    EXPECT_EQ(errorOf(device->generateKey({algorithm(Algorithm::EC)}, std::nullopt, &result)),
              static_cast<int32_t>(ErrorCode::MISSING_NOT_BEFORE));
}

TEST_F(KeyMintTest, AttestsWithTheFactorysKeys) {
    expectNewKey({});
    const KeyParameters parameters = withCertificate({
            algorithm(Algorithm::EC),
            blob(Tag::ATTESTATION_CHALLENGE, {1}),
            blob(Tag::ATTESTATION_APPLICATION_ID, {2}),
            blob(Tag::APPLICATION_DATA, {3}),
    });
    KeyCreationResult result;
    EXPECT_EQ(errorOf(device->generateKey(parameters, std::nullopt, &result)),
              static_cast<int32_t>(ErrorCode::ATTESTATION_KEYS_NOT_PROVISIONED));

    const std::map<std::string, std::string> files = {
            {"GAK_RSA.private", "a"}, {"GAK_EC.private", "b"},  {"SAK_EC.private", "c"},
            {"gakrsacert0.der", "r0"}, {"gakrsacert1.der", "r1"}, {"gakrsacert2.der", "r2"},
            {"gakeccert0.der", "e0"}, {"gakeccert1.der", "e1"},  {"gakeccert2.der", "e2"},
            {"sakeccert0.der", "s0"}, {"sakeccert1.der", "s1"},
    };
    for (const auto& [name, content] : files) {
        ASSERT_TRUE(android::base::WriteStringToFile(
                content, std::string(factory.path) + "/" + name));
    }

    struct Case {
        uint32_t int0;
        uint64_t long0;
        std::vector<std::string> chain;
    };
    for (const Case& test : {Case{0, 0, {"leaf", "s0", "s1"}},
                             Case{1, 1, {"leaf", "r0", "r1", "r2"}},
                             Case{3, 1, {"leaf", "e0", "e1", "e2"}}}) {
        app.handle(skeymast::kAttestKey, [&](const ReceivedRequest& request) {
            EXPECT_EQ(request.key, kHardwareKey);
            EXPECT_EQ(request.params.size(), 9u);
            EXPECT_EQ(request.find(KM_TAG_ATTESTATION_CHALLENGE)->blob, Bytes{1});
            EXPECT_EQ(request.find(KM_TAG_APPLICATION_DATA)->blob, Bytes{3});
            EXPECT_EQ(request.find(0x900013fd)->blob, Bytes{'a'});
            EXPECT_EQ(request.find(0x900013fe)->blob, Bytes{'b'});
            EXPECT_EQ(request.find(0x900013ff)->blob, Bytes{'c'});
            EXPECT_EQ(request.find(0x90001400)->blob, Bytes({'r', '0'}));
            EXPECT_EQ(request.find(0x90001403)->blob, Bytes({'e', '0'}));
            EXPECT_EQ(request.find(0x90001406)->blob, Bytes({'s', '0'}));
            Response response;
            response.int0 = test.int0;
            response.long0 = test.long0;
            response.bin0 = {'l', 'e', 'a', 'f'};
            return response;
        });
        ASSERT_TRUE(device->generateKey(parameters, std::nullopt, &result).isOk());
        std::vector<std::string> chain;
        for (const Certificate& certificate : result.certificateChain) {
            chain.emplace_back(certificate.encodedCertificate.begin(),
                               certificate.encodedCertificate.end());
        }
        EXPECT_EQ(chain, test.chain);
    }
}

TEST_F(KeyMintTest, LeavesToSoftwareWhatTheApplicationCant) {
    const KeyParameters agreement = {algorithm(Algorithm::EC), purpose(KeyPurpose::AGREE_KEY)};
    const KeyParameters attest = {algorithm(Algorithm::EC), purpose(KeyPurpose::ATTEST_KEY)};
    const KeyParameters curve25519 = {
            algorithm(Algorithm::EC),
            {Tag::EC_CURVE, Value::make<Value::ecCurve>(EcCurve::CURVE_25519)}};
    const KeyParameters mgf = {algorithm(Algorithm::RSA),
                               digest(Digest::SHA_2_256, Tag::RSA_OAEP_MGF_DIGEST)};
    int generated = 0;
    for (const KeyParameters& parameters : {agreement, attest, curve25519, mgf}) {
        KeyCreationResult result;
        ASSERT_TRUE(device->generateKey(parameters, std::nullopt, &result).isOk());
        EXPECT_EQ(result.keyBlob, Bytes({2, 0xcc}));
        EXPECT_EQ(software->generated, ++generated);
    }
    EXPECT_TRUE(app.requests().empty());

    BeginResult begun;
    ASSERT_TRUE(device->begin(KeyPurpose::AGREE_KEY, {2, 0xcc}, {}, std::nullopt, &begun).isOk());
    EXPECT_EQ(software->begunWith, kSoftwareKey);
}

TEST_F(KeyMintTest, AttestsWithAnAttestKeyInSoftware) {
    KeyCreationResult result;
    AttestationKey key;
    key.keyBlob = {1, 0xaa};
    EXPECT_EQ(errorOf(device->generateKey({algorithm(Algorithm::EC)}, key, &result)),
              KM_ERROR_INCOMPATIBLE_PURPOSE);
    key.keyBlob = {2, 0xdd};
    ASSERT_TRUE(device->generateKey({algorithm(Algorithm::EC)}, key, &result).isOk());
    EXPECT_EQ(software->attestationKey->keyBlob, Bytes{0xdd});
}

TEST_F(KeyMintTest, RefusesEarlyBootKeys) {
    KeyCreationResult result;
    EXPECT_EQ(errorOf(device->generateKey({algorithm(Algorithm::AES), flag(Tag::EARLY_BOOT_ONLY)},
                                          std::nullopt, &result)),
              KM_ERROR_UNSUPPORTED_TAG);
}

TEST_F(KeyMintTest, SaysThatTheMasksDigestIsSha1) {
    expectNewKey({Param::of(KM_TAG_PADDING, KM_PAD_RSA_OAEP)});
    KeyCreationResult result;
    ASSERT_TRUE(device->generateKey({digest(Digest::SHA1, Tag::RSA_OAEP_MGF_DIGEST)}, std::nullopt,
                                    &result)
                        .isOk());
    EXPECT_EQ(result.keyCharacteristics.at(0).authorizations,
              KeyParameters({padding(PaddingMode::RSA_OAEP),
                             digest(Digest::SHA1, Tag::RSA_OAEP_MGF_DIGEST)}));
    EXPECT_EQ(app.requests(skeymast::kGenerateKey).at(0).find(KM_TAG_RSA_OAEP_MGF_DIGEST),
              nullptr);

    BeginResult begun;
    EXPECT_EQ(errorOf(device->begin(KeyPurpose::DECRYPT, {1, 2},
                                    {digest(Digest::SHA_2_256, Tag::RSA_OAEP_MGF_DIGEST)},
                                    std::nullopt, &begun)),
              KM_ERROR_INCOMPATIBLE_MGF_DIGEST);
}

TEST_F(KeyMintTest, ImportsAWrappedKey) {
    const bssl::UniquePtr<EVP_PKEY> key = newEcKey();
    expectNewKey({Param::of(KM_TAG_ALGORITHM, KM_ALGORITHM_EC)});
    expectKeyPair(key.get());
    KeyCreationResult result;
    ASSERT_TRUE(device->importWrappedKey({1}, {1, 0x55}, {3}, {}, 4, 5, &result).isOk());
    EXPECT_EQ(result.certificateChain.size(), 1u);
    const ReceivedRequest request = app.requests(skeymast::kImportWrappedKey).at(0);
    EXPECT_EQ(request.long0, 4u);
    EXPECT_EQ(request.long1, 5u);
    EXPECT_EQ(request.bin0, Bytes{1});
    EXPECT_EQ(request.bin1, Bytes{3});
    EXPECT_EQ(request.key, Bytes{0x55});
}

TEST_F(KeyMintTest, ChecksWhoMadeAKey) {
    std::vector<KeyCharacteristics> characteristics;
    for (const Bytes& unknown : {Bytes(), Bytes{0}, Bytes{3, 1}}) {
        EXPECT_EQ(errorOf(device->getKeyCharacteristics(unknown, {}, {}, &characteristics)),
                  KM_ERROR_INVALID_KEY_BLOB);
    }
    // Whatever it is, it is gone
    EXPECT_TRUE(device->deleteKey({}).isOk());
}

TEST_F(KeyMintTest, UpgradesAKey) {
    app.handle(skeymast::kUpgradeKey, [](const ReceivedRequest& request) {
        EXPECT_EQ(request.int0, 1u);
        Response response;
        if (request.key == Bytes{7}) response.bin1 = {8};
        return response;
    });
    Bytes upgraded;
    ASSERT_TRUE(device->upgradeKey({1, 7}, {}, &upgraded).isOk());
    EXPECT_EQ(upgraded, Bytes({1, 8}));
    ASSERT_TRUE(device->upgradeKey({1, 9}, {}, &upgraded).isOk());
    EXPECT_TRUE(upgraded.empty());
}

class OperationTest : public KeyMintTest {
  protected:
    void begin(const std::optional<HardwareAuthToken>& token = std::nullopt) {
        app.handle(skeymast::kBegin, [](const auto&) {
            Response response;
            response.long0 = 0x8000000000000001;
            response.params = {Param::of(KM_TAG_NONCE, Bytes{4})};
            return response;
        });
        app.handle(skeymast::kAbort, [](const auto&) { return Response(); });
        // The application takes whole blocks of 16 bytes, and gives them back
        app.handle(skeymast::kUpdate, [](const ReceivedRequest& request) {
            EXPECT_EQ(request.long0, 0x8000000000000001);
            Response response;
            response.int0 = static_cast<uint32_t>(request.bin0->size() / 16 * 16);
            response.bin0.assign(request.bin0->begin(), request.bin0->begin() + response.int0);
            return response;
        });
        app.handle(skeymast::kFinish, [](const ReceivedRequest& request) {
            Response response;
            response.bin0 = *request.bin0;
            response.bin0.push_back(0xff);
            return response;
        });
        BeginResult result;
        ASSERT_TRUE(device->begin(KeyPurpose::ENCRYPT, {1, 0xaa}, {}, token, &result).isOk());
        EXPECT_EQ(static_cast<uint64_t>(result.challenge), 0x8000000000000001);
        EXPECT_EQ(result.params, KeyParameters({blob(Tag::NONCE, {4})}));
        operation = result.operation;
    }

    static Bytes counted(size_t size) {
        Bytes data(size);
        for (size_t i = 0; i < size; i++) data[i] = static_cast<uint8_t>(i * 7);
        return data;
    }

    std::shared_ptr<IKeyMintOperation> operation;
};

TEST_F(OperationTest, PassesAllDataOn) {
    // Around the size of a piece, and in parts of a block
    for (size_t size : {0u, 5u, 16u, 100u, 0x17c00u, 0x17c05u, 300'001u}) {
        SCOPED_TRACE(size);
        begin();
        const Bytes data = counted(size);
        Bytes received, output;
        const size_t half = size / 2;
        ASSERT_TRUE(operation->update(Bytes(data.begin(), data.begin() + half), {}, {}, &output)
                            .isOk());
        received = output;
        ASSERT_TRUE(operation->finish(Bytes(data.begin() + half, data.end()), {}, {}, {}, {},
                                      &output)
                            .isOk());
        received.insert(received.end(), output.begin(), output.end());
        Bytes expected = data;
        expected.push_back(0xff);
        EXPECT_EQ(received, expected);
        EXPECT_EQ(errorOf(operation->abort()), KM_ERROR_INVALID_OPERATION_HANDLE);
    }
    EXPECT_TRUE(app.requests(skeymast::kAbort).empty());
}

TEST_F(OperationTest, PassesTokensOn) {
    begin(authToken());
    const Bytes expected = toBytes(authToken());
    ASSERT_EQ(expected.size(), 69u);
    EXPECT_EQ(app.requests(skeymast::kBegin).at(0).find(0x900003ea)->blob, expected);

    secureclock::TimeStampToken clock;
    clock.challenge = -2;
    clock.timestamp.milliSeconds = 99;
    clock.mac = Bytes(32, 0x33);
    ASSERT_TRUE(operation->updateAad({1, 2}, authToken(), clock).isOk());
    const ReceivedRequest request = app.requests(skeymast::kUpdate).at(0);
    EXPECT_EQ(request.find(KM_TAG_ASSOCIATED_DATA)->blob, Bytes({1, 2}));
    EXPECT_EQ(request.find(0x900003ea)->blob, expected);
    const auto token = skeymast::decodeVerificationToken(request.find(0x90001450)->blob);
    ASSERT_TRUE(token);
    EXPECT_EQ(token->challenge, static_cast<uint64_t>(-2));
    EXPECT_EQ(token->timestamp, 99u);
    EXPECT_EQ(token->mac, clock.mac);
}

TEST_F(OperationTest, EndsWithAnError) {
    begin();
    app.handle(skeymast::kUpdate, [](const auto&) {
        Response response;
        response.error = KM_ERROR_KEY_USER_NOT_AUTHENTICATED;
        return response;
    });
    Bytes output;
    EXPECT_EQ(errorOf(operation->update({1}, {}, {}, &output)),
              KM_ERROR_KEY_USER_NOT_AUTHENTICATED);
    EXPECT_EQ(errorOf(operation->finish({}, {}, {}, {}, {}, &output)),
              KM_ERROR_INVALID_OPERATION_HANDLE);
}

TEST_F(OperationTest, AbortsWhenDropped) {
    begin();
    operation.reset();
    const auto aborts = app.requests(skeymast::kAbort);
    ASSERT_EQ(aborts.size(), 1u);
    EXPECT_EQ(aborts[0].long0, 0x8000000000000001);
}

TEST(SharedSecretTest, SharesWithOneOther) {
    FakeSkeymast app;
    app.handle(skeymast::kGetHmacSharingParameters, [](const auto&) {
        Response response;
        response.bin1 = Bytes(32, 1);
        return response;
    });
    app.handle(skeymast::kComputeSharedHmac, [](const auto&) {
        Response response;
        response.bin0 = Bytes(32, 9);
        return response;
    });
    const auto secret = ndk::SharedRefBase::make<SharedSecret>(app.client());
    sharedsecret::SharedSecretParameters params;
    ASSERT_TRUE(secret->getSharedSecretParameters(&params).isOk());
    EXPECT_TRUE(params.seed.empty());
    EXPECT_EQ(params.nonce, Bytes(32, 1));

    Bytes check;
    ASSERT_TRUE(secret->computeSharedSecret({params}, &check).isOk());
    EXPECT_EQ(check, Bytes(32, 9));
    EXPECT_EQ(app.requests().back().bin0, params.nonce);
    EXPECT_EQ(app.requests().back().bin1, std::nullopt);

    sharedsecret::SharedSecretParameters other = {Bytes(32, 2), Bytes(32, 3)};
    ASSERT_TRUE(secret->computeSharedSecret({params, other}, &check).isOk());
    EXPECT_EQ(app.requests().back().bin1->size(), 64u);
    EXPECT_FALSE(secret->computeSharedSecret({params, other, other}, &check).isOk());
}

TEST(SecureClockTest, TellsTheTime) {
    FakeSkeymast app;
    app.handle(skeymast::kVerifyAuthorization, [](const ReceivedRequest& request) {
        Response response;
        response.bin0 = *skeymast::encode(
                {.challenge = *request.long0, .timestamp = 1234, .mac = Bytes(32, 5)});
        return response;
    });
    const auto clock = ndk::SharedRefBase::make<SecureClock>(app.client());
    secureclock::TimeStampToken token;
    ASSERT_TRUE(clock->generateTimeStamp(-5, &token).isOk());
    EXPECT_EQ(token.challenge, -5);
    EXPECT_EQ(token.timestamp.milliSeconds, 1234);
    EXPECT_EQ(token.mac, Bytes(32, 5));
}

class GatekeeperTest : public ::testing::Test {
  protected:
    static Bytes handle() {
        Bytes handle(58);
        handle[0] = 2;
        handle[1] = 0x34;
        handle[2] = 0x12;
        return handle;
    }

    void answer(uint32_t command, Response response) {
        app.handle(command, [=](const auto&) { return response; });
    }

    FakeSkeymast app;
    std::shared_ptr<Gatekeeper> device = ndk::SharedRefBase::make<Gatekeeper>(app.client());
};

TEST_F(GatekeeperTest, Enrolls) {
    Response response;
    response.bin0 = handle();
    answer(0x201, response);
    gatekeeper::GatekeeperEnrollResponse result;
    ASSERT_TRUE(device->enroll(10, {}, {}, {'1', '2'}, &result).isOk());
    EXPECT_EQ(result.statusCode, Gatekeeper::STATUS_OK);
    EXPECT_EQ(result.secureUserId, 0x1234);
    EXPECT_EQ(result.data, handle());
    const ReceivedRequest& request = app.requests().back();
    EXPECT_EQ(request.int0, 10u);
    EXPECT_EQ(request.key, Bytes());
    EXPECT_EQ(request.bin0, Bytes());
    EXPECT_EQ(request.bin1, Bytes({'1', '2'}));
}

TEST_F(GatekeeperTest, RefusesWhatIsNoHandle) {
    gatekeeper::GatekeeperEnrollResponse enrolled;
    gatekeeper::GatekeeperVerifyResponse verified;
    EXPECT_EQ(errorOf(device->enroll(0, {1}, {1}, {1}, &enrolled)),
              Gatekeeper::ERROR_GENERAL_FAILURE);
    EXPECT_EQ(errorOf(device->enroll(0, {}, {}, {}, &enrolled)),
              Gatekeeper::ERROR_GENERAL_FAILURE);
    EXPECT_EQ(errorOf(device->verify(0, 1, {}, {1}, &verified)),
              Gatekeeper::ERROR_GENERAL_FAILURE);
    EXPECT_TRUE(app.requests().empty());
}

TEST_F(GatekeeperTest, Verifies) {
    hw_auth_token_t token = {};
    token.challenge = 77;
    token.user_id = 0x1234;
    token.authenticator_type = htobe32(HW_AUTH_PASSWORD);
    token.timestamp = htobe64(4321);
    memset(token.hmac, 8, sizeof(token.hmac));
    Response response;
    response.bin0.resize(sizeof(token));
    memcpy(response.bin0.data(), &token, sizeof(token));
    answer(0x202, response);

    gatekeeper::GatekeeperVerifyResponse result;
    ASSERT_TRUE(device->verify(0, 77, handle(), {'1'}, &result).isOk());
    EXPECT_EQ(result.statusCode, Gatekeeper::STATUS_OK);
    EXPECT_EQ(result.hardwareAuthToken.challenge, 77);
    EXPECT_EQ(result.hardwareAuthToken.userId, 0x1234);
    EXPECT_EQ(result.hardwareAuthToken.authenticatorType, HardwareAuthenticatorType::PASSWORD);
    EXPECT_EQ(result.hardwareAuthToken.timestamp.milliSeconds, 4321);
    EXPECT_EQ(result.hardwareAuthToken.mac, Bytes(32, 8));
    // KeyMint hands the same bytes back to the application
    EXPECT_EQ(toBytes(result.hardwareAuthToken), response.bin0);

    response.int0 = 1;
    answer(0x202, response);
    ASSERT_TRUE(device->verify(0, 77, handle(), {'1'}, &result).isOk());
    EXPECT_EQ(result.statusCode, Gatekeeper::STATUS_REENROLL);
}

TEST_F(GatekeeperTest, TellsAWrongPasswordFromOneTooSoon) {
    Response response;
    response.error = -603;
    answer(0x202, response);
    gatekeeper::GatekeeperVerifyResponse result;
    EXPECT_EQ(errorOf(device->verify(0, 0, handle(), {'1'}, &result)),
              Gatekeeper::ERROR_GENERAL_FAILURE);
    response.long0 = 30000;
    answer(0x202, response);
    ASSERT_TRUE(device->verify(0, 0, handle(), {'1'}, &result).isOk());
    EXPECT_EQ(result.statusCode, Gatekeeper::ERROR_RETRY_TIMEOUT);
    EXPECT_EQ(result.timeoutMs, 30000);
}

}  // namespace
}  // namespace gts6lwifi
