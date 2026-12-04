#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The ML-KEM-768 exchange that gives the tunnel a preshared key, which keeps
// its handshakes secret from a quantum computer that breaks X25519. Level 2.
// The host sends the 1184 byte encapsulation key of a key pair it made and then
// the key's ML-DSA-65 signature in three datagrams of 1103 bytes. The device
// answers a signature by the host's compiled in key with the 1088 byte
// ciphertext of a new secret. The host sends the SHA3-256 of "esp_worm" and the
// secret. The device echoes it and makes the secret the host's preshared key.
// It sends and takes packets only through the tunnel. A reset forgets the key.

#include <hx/libhatchet.h>

#if !defined ESP_WORM_PRESHARED_KEY_PORT
#define ESP_WORM_PRESHARED_KEY_PORT 51822
#endif

// Called once on lwIP's thread after `esp_worm_tunnel_start`.
hxattr_nodiscard bool esp_worm_preshared_key_start(void);
