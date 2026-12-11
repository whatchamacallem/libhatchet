#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The SHA-256 of FIPS 180-4, fed in parts. Level 0. It digests the files and
// the commit records of hxesp_worm_store, which any host can check with its own
// SHA-256.

#include <hx/hxarray.hpp>

constexpr hxsize_t c_hxesp_worm_sha256_size = 32;

using hxesp_worm_sha256_digest = hxarray<uint8_t, c_hxesp_worm_sha256_size>;

class hxesp_worm_sha256 {
public:
	hxesp_worm_sha256(void) { reset(); }

	// Feeds `count_` bytes.
	void add(const void* bytes_, size_t count_);

	// Writes the digest of the bytes fed since the last reset and resets.
	void finish(hxesp_worm_sha256_digest& digest_);

	void reset(void);

private:
	void compress_(const uint8_t* block_);

	hxarray<uint32_t, 8> m_state_;
	hxarray<uint8_t, 64> m_block_;
	uint64_t m_byte_count_;
};
