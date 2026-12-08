#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The ML-KEM-768 exchange that gives the tunnel a preshared key, which keeps
// its handshakes secret from a quantum computer that breaks X25519. Level 2.
// The host sends the 1184 byte encapsulation key of a key pair it made and then
// the key's ML-DSA-65 signature in three datagrams of 1103 bytes. The device
// answers a signature by the host's compiled in key with the 1088 byte
// ciphertext of a new secret. The host sends the SHA3-256 of "hxesp_worm" and
// the secret. The device echoes it and makes the secret the host's preshared
// key. It sends and takes packets only through the tunnel. A reset forgets the
// key.

#include <hx/hxexpected.hpp>
#include <hx/hxvector.hpp>

#include "hxesp_worm_tunnel.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#if !defined HXESP_WORM_PRESHARED_KEY_PORT
#define HXESP_WORM_PRESHARED_KEY_PORT 51822
#endif

#if !defined HXESP_WORM_PRESHARED_KEY_WAIT_MS
// How long the host has for each half of its first exchange.
#define HXESP_WORM_PRESHARED_KEY_WAIT_MS 30000u
#endif

// The FIPS 203 size of an ML-KEM-768 encapsulation key and the FIPS 204 size of
// its ML-DSA-65 signature.
constexpr hxsize_t c_hxesp_worm_encapsulation_key_size = 1184;
constexpr hxsize_t c_hxesp_worm_signature_size = 3309;

// How far the host's first exchange got, in order.
enum class hxesp_worm_first_exchange : uint8_t {
	waiting,
	refused,
	verified,
	mismatched,
	confirmed
};

// Must be static, as lwIP keeps its address.
class hxesp_worm_preshared_key {
public:
	explicit hxesp_worm_preshared_key(hxesp_worm_tunnel& tunnel_) : m_tunnel_(tunnel_) { }

	// Called once on lwIP's thread after the tunnel is started.
	hxattr_nodiscard bool start(void);

	// Waits for the host's first confirm after `wait_signed`. Returns whether it
	// matched, after which the tunnel uses the new key.
	hxattr_nodiscard bool wait_confirmed(void);

	// Waits for the host's first encapsulation key and its signature. Returns
	// whether the host's key signed it. Called once on a task other than lwIP's
	// after `start`.
	hxattr_nodiscard bool wait_signed(void);

private:
	hxesp_worm_preshared_key(const hxesp_worm_preshared_key&) = delete;
	void operator=(const hxesp_worm_preshared_key&) = delete;

	void receive_(udp_pcb& udp_control_, pbuf& message_, const ip_addr_t& source_address_,
		u16_t source_port_);

	hxesp_worm_tunnel& m_tunnel_;

	// An encapsulation key and then as much of its signature as has come.
	hxvector<uint8_t, c_hxesp_worm_encapsulation_key_size + c_hxesp_worm_signature_size>
		m_signed_key_;

	// The secret of the last ciphertext sent, until the host confirms it.
	hxexpected<hxesp_worm_secret<c_hxesp_worm_preshared_key_size>> m_pending_secret_;

	// Given once by the signature check and once by the confirm of the first
	// exchange.
	StaticSemaphore_t m_first_exchange_storage_ = { };
	SemaphoreHandle_t m_first_exchange_semaphore_ = hxnull;
	hxesp_worm_first_exchange m_first_exchange_ = hxesp_worm_first_exchange::waiting;
};
