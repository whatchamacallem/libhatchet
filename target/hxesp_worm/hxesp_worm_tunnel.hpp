#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The WireGuard interface, its keys and its addresses. Level 1. The device
// only answers handshakes and the host is its one peer. The tunnel listens on
// every interface and does not refer to a link. No link is trusted, so every
// link gets the same encryption. Every handshake mixes in a preshared key,
// which a quantum computer that breaks X25519 lacks. It is the one the PC host
// programmed the device with until the host's exchange replaces it, and again
// after a reset. Only a holder completes a handshake, which authenticates the
// device to the host.

#include <hx/hxarray.hpp>

#include "lwip/udp.h"

extern "C" {
#include "crypto.h"
#include "wireguardif.h"
}

#if !defined HXESP_WORM_TUNNEL_ADDRESS
#define HXESP_WORM_TUNNEL_ADDRESS "10.9.0.2"
#endif

#if !defined HXESP_WORM_TUNNEL_NETMASK
#define HXESP_WORM_TUNNEL_NETMASK "255.255.255.0"
#endif

#if !defined HXESP_WORM_TUNNEL_PEER_ADDRESS
// The host's address in the tunnel, the only one allowed.
#define HXESP_WORM_TUNNEL_PEER_ADDRESS "10.9.0.1"
#endif

#if !defined HXESP_WORM_TUNNEL_PEER_KEY
#error HXESP_WORM_TUNNEL_PEER_KEY is not set.
#endif

#if !defined HXESP_WORM_TUNNEL_PORT
#define HXESP_WORM_TUNNEL_PORT 51820
#endif

#if !defined HXESP_WORM_TUNNEL_PRESHARED_KEY
#error HXESP_WORM_TUNNEL_PRESHARED_KEY is not set.
#endif

#if !defined HXESP_WORM_TUNNEL_PRIVATE_KEY
#error HXESP_WORM_TUNNEL_PRIVATE_KEY is not set.
#endif

// Key material that is wiped when it goes out of scope.
template<hxsize_t size_>
class hxesp_worm_secret {
public:
	~hxesp_worm_secret() { crypto_zero(bytes.data(), static_cast<size_t>(bytes.size_bytes())); }

	hxarray<uint8_t, size_> bytes;
};

constexpr hxsize_t c_hxesp_worm_preshared_key_size = 32;

// Must be static, as lwIP keeps its interface.
class hxesp_worm_tunnel {
public:
	// Has the PCB send and take packets only through the tunnel, whatever lwIP's
	// routes are. Called on lwIP's thread after `start`.
	void bind(udp_pcb& udp_control_) const;

	// Replaces the host's peer with one that mixes `preshared_key_` into its
	// handshakes. The session ends, so the host's next packet starts a
	// handshake. Called on lwIP's thread.
	void set_preshared_key(
		const hxesp_worm_secret<c_hxesp_worm_preshared_key_size>& preshared_key_);

	// Called once on lwIP's thread. The host's peer starts with
	// `HXESP_WORM_TUNNEL_PRESHARED_KEY`.
	hxattr_nodiscard bool start(void);

private:
	bool peer_add_(wireguardif_peer& host_peer_);

	netif m_interface_ = { };
	u8_t m_peer_index_ = WIREGUARDIF_INVALID_INDEX;
};
