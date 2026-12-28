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

#include "Certificates.h"

#include <algorithm>
#include <utility>

#include <KeyMintUtils.h>
#include <android-base/file.h>
#include <android-base/logging.h>
#include <hardware/keymaster_defs.h>
#include <keymaster/authorization_set.h>
#include <keymaster/km_openssl/certificate_utils.h>
#include <openssl/bytestring.h>
#include <openssl/evp.h>
#include <openssl/mem.h>
#include <openssl/nid.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

namespace gts6lwifi {

using keymint::Certificate;
using keymint::ErrorCode;
using keymint::km_utils::KmParamSet;
using skeymast::Bytes;
using skeymast::Param;
using skeymast::Params;

namespace {

// Samsung's tags for the factory's keys and the first certificate of each
constexpr uint32_t kTagRsaKey = KM_BYTES | 5117;
constexpr uint32_t kTagEcKey = KM_BYTES | 5118;
constexpr uint32_t kTagSamsungEcKey = KM_BYTES | 5119;
constexpr uint32_t kTagRsaCertificate = KM_BYTES | 5120;
constexpr uint32_t kTagEcCertificate = KM_BYTES | 5123;
constexpr uint32_t kTagSamsungEcCertificate = KM_BYTES | 5126;

struct SigningDigest {
    keymaster_digest_t digest;
    const EVP_MD* (*md)();
    int rsaNid;
    int ecdsaNid;
};

// By preference
constexpr SigningDigest kSigningDigests[] = {
        {KM_DIGEST_SHA_2_256, EVP_sha256, NID_sha256WithRSAEncryption, NID_ecdsa_with_SHA256},
        {KM_DIGEST_SHA_2_512, EVP_sha512, NID_sha512WithRSAEncryption, NID_ecdsa_with_SHA512},
        {KM_DIGEST_SHA_2_384, EVP_sha384, NID_sha384WithRSAEncryption, NID_ecdsa_with_SHA384},
};

// The algorithm of an RSASSA-PSS signature: RFC 4055, 3.1. The application
// uses the same digest for MGF1, and a salt of the digest's length.
bssl::UniquePtr<X509_ALGOR> pssAlgorithm(const EVP_MD* md) {
    static constexpr uint8_t kRsassaPss[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0a};
    static constexpr uint8_t kMgf1[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x08};
    constexpr CBS_ASN1_TAG kTag = CBS_ASN1_CONTEXT_SPECIFIC | CBS_ASN1_CONSTRUCTED;

    bssl::ScopedCBB cbb;
    CBB algorithm, params, hash, mgf, mgfAlgorithm, saltLength;
    uint8_t* der = nullptr;
    size_t size = 0;
    if (!CBB_init(cbb.get(), 128) ||
        !CBB_add_asn1(cbb.get(), &algorithm, CBS_ASN1_SEQUENCE) ||
        !CBB_add_asn1_element(&algorithm, CBS_ASN1_OBJECT, kRsassaPss, sizeof(kRsassaPss)) ||
        !CBB_add_asn1(&algorithm, &params, CBS_ASN1_SEQUENCE) ||
        !CBB_add_asn1(&params, &hash, kTag | 0) || !EVP_marshal_digest_algorithm(&hash, md) ||
        !CBB_add_asn1(&params, &mgf, kTag | 1) ||
        !CBB_add_asn1(&mgf, &mgfAlgorithm, CBS_ASN1_SEQUENCE) ||
        !CBB_add_asn1_element(&mgfAlgorithm, CBS_ASN1_OBJECT, kMgf1, sizeof(kMgf1)) ||
        !EVP_marshal_digest_algorithm(&mgfAlgorithm, md) ||
        !CBB_add_asn1(&params, &saltLength, kTag | 2) ||
        !CBB_add_asn1_uint64(&saltLength, EVP_MD_size(md)) || !CBB_finish(cbb.get(), &der, &size)) {
        return nullptr;
    }
    bssl::UniquePtr<uint8_t> owner(der);
    const uint8_t* in = der;
    return bssl::UniquePtr<X509_ALGOR>(d2i_X509_ALGOR(nullptr, &in, static_cast<long>(size)));
}

bssl::UniquePtr<X509_ALGOR> algorithm(int nid, bool hasNullParameters) {
    bssl::UniquePtr<X509_ALGOR> algorithm(X509_ALGOR_new());
    if (!algorithm || !X509_ALGOR_set0(algorithm.get(), OBJ_nid2obj(nid),
                                       hasNullParameters ? V_ASN1_NULL : V_ASN1_UNDEF, nullptr)) {
        return nullptr;
    }
    return algorithm;
}

// How a key can sign its own certificate
struct SelfSignature {
    Params params;
    bssl::UniquePtr<X509_ALGOR> algorithm;
};

std::optional<SelfSignature> selfSignature(const Params& key) {
    const auto has = [&](uint32_t tag, uint64_t value) {
        return std::ranges::find(key, Param::of(tag, value)) != key.end();
    };
    if (!has(KM_TAG_PURPOSE, KM_PURPOSE_SIGN) || !has(KM_TAG_NO_AUTH_REQUIRED, 1)) {
        return std::nullopt;
    }
    const auto* digest = std::ranges::find_if(kSigningDigests, [&](const SigningDigest& entry) {
        return has(KM_TAG_DIGEST, entry.digest);
    });
    if (digest == std::ranges::end(kSigningDigests)) return std::nullopt;

    SelfSignature signature;
    signature.params.push_back(Param::of(KM_TAG_DIGEST, digest->digest));
    if (has(KM_TAG_ALGORITHM, KM_ALGORITHM_EC)) {
        signature.algorithm = algorithm(digest->ecdsaNid, false);
    } else if (has(KM_TAG_PADDING, KM_PAD_RSA_PKCS1_1_5_SIGN)) {
        signature.params.push_back(Param::of(KM_TAG_PADDING, KM_PAD_RSA_PKCS1_1_5_SIGN));
        signature.algorithm = algorithm(digest->rsaNid, true);
    } else if (has(KM_TAG_PADDING, KM_PAD_RSA_PSS)) {
        signature.params.push_back(Param::of(KM_TAG_PADDING, KM_PAD_RSA_PSS));
        signature.algorithm = pssAlgorithm(digest->md());
    }
    if (!signature.algorithm) return std::nullopt;

    for (const Param& param : key) {
        const auto tag = static_cast<keymaster_tag_t>(param.tag);
        if (tag == KM_TAG_APPLICATION_ID || tag == KM_TAG_APPLICATION_DATA) {
            signature.params.push_back(param);
        }
    }
    return signature;
}

bool signCertificate(X509* certificate, const Params& key, const Signer& sign) {
    std::optional<SelfSignature> how = selfSignature(key);
    if (!how) return false;

    // The signed part names the algorithm too
    uint8_t* der = nullptr;
    if (!X509_set1_signature_algo(certificate, how->algorithm.get())) return false;
    const int size = i2d_re_X509_tbs(certificate, &der);
    if (size < 0) return false;
    bssl::UniquePtr<uint8_t> owner(der);

    const std::optional<Bytes> signature =
            sign(how->params, std::span(der, static_cast<size_t>(size)));
    return signature &&
           X509_set1_signature_value(certificate, signature->data(), signature->size());
}

// KeyMint asks for "an empty signature" of a key that can't sign. As in
// AOSP's own implementation, that is a zero byte.
bool fakeSignature(X509* certificate) {
    static constexpr uint8_t kNoSignature = 0;
    bssl::UniquePtr<X509_ALGOR> rsa = algorithm(NID_sha256WithRSAEncryption, true);
    return rsa && X509_set1_signature_algo(certificate, rsa.get()) &&
           X509_set1_signature_value(certificate, &kNoSignature, sizeof(kNoSignature));
}

}  // namespace

FactoryKeys::FactoryKeys(std::string directory) : mDirectory(std::move(directory)) {}

std::optional<Bytes> FactoryKeys::read(const std::string& name) const {
    std::string content;
    if (!android::base::ReadFileToString(mDirectory + "/" + name, &content)) {
        PLOG(ERROR) << "can't read " << name;
        return std::nullopt;
    }
    return Bytes(content.begin(), content.end());
}

std::optional<Params> FactoryKeys::attestationParams() const {
    static constexpr std::pair<uint32_t, const char*> kFiles[] = {
            {kTagRsaKey, "GAK_RSA.private"},
            {kTagEcKey, "GAK_EC.private"},
            {kTagSamsungEcKey, "SAK_EC.private"},
            {kTagRsaCertificate, "gakrsacert0.der"},
            {kTagEcCertificate, "gakeccert0.der"},
            {kTagSamsungEcCertificate, "sakeccert0.der"},
    };
    Params params;
    for (const auto& [tag, name] : kFiles) {
        std::optional<Bytes> content = read(name);
        if (!content) return std::nullopt;
        params.push_back(Param::of(tag, std::move(*content)));
    }
    return params;
}

std::optional<CertificateChain> FactoryKeys::chain(const skeymast::Response& response) const {
    std::vector<const char*> names;
    if (response.long0 == 0) {
        names = {"sakeccert0.der", "sakeccert1.der"};
    } else if (response.int0 == 1) {
        names = {"gakrsacert0.der", "gakrsacert1.der", "gakrsacert2.der"};
    } else {
        names = {"gakeccert0.der", "gakeccert1.der", "gakeccert2.der"};
    }

    CertificateChain chain = {Certificate{response.bin0}};
    for (const char* name : names) {
        std::optional<Bytes> certificate = read(name);
        if (!certificate) return std::nullopt;
        chain.push_back(Certificate{std::move(*certificate)});
    }
    return chain;
}

std::variant<CertificateChain, ErrorCode> makeCertificate(const KeyParameters& parameters,
                                                          std::span<const uint8_t> publicKey,
                                                          const Signer& sign) {
    const KmParamSet set(parameters);
    const ::keymaster::AuthorizationSet authorizations(set);
    ::keymaster::CertificateCallerParams params;
    keymaster_error_t error = ::keymaster::get_certificate_params(
            authorizations, &params, ::keymaster::KmVersion::KEYMINT_1);
    if (error != KM_ERROR_OK) return static_cast<ErrorCode>(error);
    params.is_signing_key = authorizations.Contains(::keymaster::TAG_PURPOSE, KM_PURPOSE_SIGN);
    params.is_encryption_key =
            authorizations.Contains(::keymaster::TAG_PURPOSE, KM_PURPOSE_DECRYPT);

    CBS cbs;
    CBS_init(&cbs, publicKey.data(), publicKey.size());
    bssl::UniquePtr<EVP_PKEY> key(EVP_parse_public_key(&cbs));
    if (!key) return ErrorCode::UNKNOWN_ERROR;

    ::keymaster::X509_Ptr certificate;
    error = ::keymaster::make_cert(key.get(), params.subject_name.get(), params, &certificate);
    if (error != KM_ERROR_OK) return static_cast<ErrorCode>(error);

    if (!signCertificate(certificate.get(), toParams(parameters), sign) &&
        !fakeSignature(certificate.get())) {
        return ErrorCode::UNKNOWN_ERROR;
    }

    uint8_t* der = nullptr;
    const int size = i2d_X509(certificate.get(), &der);
    if (size < 0) return ErrorCode::UNKNOWN_ERROR;
    bssl::UniquePtr<uint8_t> owner(der);
    return CertificateChain{Certificate{Bytes(der, der + size)}};
}

}  // namespace gts6lwifi
