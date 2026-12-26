/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Trust for libcamera's IPA modules on this device, in place of
 * libcamera's module signatures (pub_key.cpp and the generated
 * ipa_pub_key.cpp).
 *
 * libcamera runs an IPA module in the camera's process when its signature
 * verifies against a key generated with OpenSSL at build time, and in a
 * process of its own otherwise. Android's build has no OpenSSL to sign
 * with. The modules here are on the vendor partition, which verified boot
 * protects, and are built with the rest of the camera stack: every module
 * libcamera finds in IPA_MODULE_DIR verifies.
 */

#include "libcamera/internal/ipa_manager.h"
#include "libcamera/internal/pub_key.h"

namespace libcamera {

const uint8_t IPAManager::publicKeyData_[] = { 0 };

const PubKey IPAManager::pubKey_{ { IPAManager::publicKeyData_ } };

PubKey::PubKey([[maybe_unused]] std::span<const uint8_t> key)
	: valid_(true)
{
}

PubKey::~PubKey() = default;

bool PubKey::verify([[maybe_unused]] std::span<const uint8_t> data,
		    [[maybe_unused]] std::span<const uint8_t> sig) const
{
	return true;
}

} /* namespace libcamera */
