// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include "hxesp_worm_sha256.hpp"

#include <string.h>

namespace {

constexpr uint32_t c_round_constants[64] = {
	0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
	0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
	0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
	0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
	0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
	0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
	0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
	0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
	0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
	0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
	0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

constexpr uint32_t c_initial_state[8] = {
	0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
	0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
};

constexpr size_t c_block_size = 64u;

inline uint32_t rotate_right(uint32_t word, unsigned int bit_count) {
	return (word >> bit_count) | (word << (32u - bit_count));
}

} // namespace

void hxesp_worm_sha256::reset(void) {
	::memcpy(m_state_.data(), c_initial_state, sizeof c_initial_state);
	m_byte_count_ = 0u;
}

void hxesp_worm_sha256::add(const void* bytes, size_t count) {
	const uint8_t* next_byte = static_cast<const uint8_t*>(bytes);
	size_t block_used = static_cast<size_t>(m_byte_count_ % c_block_size);
	m_byte_count_ += count;
	while(count != 0u) {
		const size_t part_size = count < c_block_size - block_used ? count
			: c_block_size - block_used;
		::memcpy(m_block_.data() + block_used, next_byte, part_size);
		next_byte += part_size;
		count -= part_size;
		block_used += part_size;
		if(block_used == c_block_size) {
			compress_(m_block_.data());
			block_used = 0u;
		}
	}
}

void hxesp_worm_sha256::finish(hxesp_worm_sha256_digest& digest) {
	const uint64_t bit_count = m_byte_count_ * 8u;
	size_t block_used = static_cast<size_t>(m_byte_count_ % c_block_size);
	m_block_[static_cast<hxsize_t>(block_used++)] = 0x80u;
	if(block_used > c_block_size - 8u) {
		::memset(m_block_.data() + block_used, 0, c_block_size - block_used);
		compress_(m_block_.data());
		block_used = 0u;
	}
	::memset(m_block_.data() + block_used, 0, c_block_size - 8u - block_used);
	for(size_t byte_index = 0u; byte_index < 8u; ++byte_index) {
		m_block_[static_cast<hxsize_t>(c_block_size - 1u - byte_index)]
			= static_cast<uint8_t>(bit_count >> (8u * byte_index));
	}
	compress_(m_block_.data());
	for(hxsize_t word_index = 0; word_index < 8; ++word_index) {
		for(hxsize_t byte_index = 0; byte_index < 4; ++byte_index) {
			digest[word_index * 4 + byte_index]
				= static_cast<uint8_t>(m_state_[word_index] >> (24 - 8 * byte_index));
		}
	}
	reset();
}

void hxesp_worm_sha256::compress_(const uint8_t* block) {
	uint32_t schedule[64];
	for(size_t word_index = 0u; word_index < 16u; ++word_index) {
		const uint8_t* word_bytes = block + word_index * 4u;
		schedule[word_index] = (static_cast<uint32_t>(word_bytes[0]) << 24)
			| (static_cast<uint32_t>(word_bytes[1]) << 16)
			| (static_cast<uint32_t>(word_bytes[2]) << 8) | word_bytes[3];
	}
	for(size_t word_index = 16u; word_index < 64u; ++word_index) {
		const uint32_t word_15 = schedule[word_index - 15u];
		const uint32_t word_2 = schedule[word_index - 2u];
		schedule[word_index] = schedule[word_index - 16u] + schedule[word_index - 7u]
			+ (rotate_right(word_15, 7u) ^ rotate_right(word_15, 18u) ^ (word_15 >> 3))
			+ (rotate_right(word_2, 17u) ^ rotate_right(word_2, 19u) ^ (word_2 >> 10));
	}
	uint32_t a = m_state_[0], b = m_state_[1], c = m_state_[2], d = m_state_[3];
	uint32_t e = m_state_[4], f = m_state_[5], g = m_state_[6], h = m_state_[7];
	for(size_t round_index = 0u; round_index < 64u; ++round_index) {
		const uint32_t sum_1 = rotate_right(e, 6u) ^ rotate_right(e, 11u) ^ rotate_right(e, 25u);
		const uint32_t choice = (e & f) ^ (~e & g);
		const uint32_t temporary_1 = h + sum_1 + choice + c_round_constants[round_index]
			+ schedule[round_index];
		const uint32_t sum_0 = rotate_right(a, 2u) ^ rotate_right(a, 13u) ^ rotate_right(a, 22u);
		const uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
		const uint32_t temporary_2 = sum_0 + majority;
		h = g; g = f; f = e; e = d + temporary_1;
		d = c; c = b; b = a; a = temporary_1 + temporary_2;
	}
	m_state_[0] += a; m_state_[1] += b; m_state_[2] += c; m_state_[3] += d;
	m_state_[4] += e; m_state_[5] += f; m_state_[6] += g; m_state_[7] += h;
}
