// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include <hx/hxrange.hpp>

#include "hxesp_boot_crc.hpp"

namespace {

constexpr uint32_t c_hxesp_boot_crc_table[16] = {
	0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
	0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
	0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
	0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
};

} // namespace

uint32_t hxesp_boot_crc32(const void* bytes, size_t count, uint32_t crc) {
	hxassertf(bytes != hxnull, "hxesp_boot_crc32 null");
	crc = ~crc;
	for(const uint8_t byte : hxrange<const uint8_t*>(static_cast<const uint8_t*>(bytes), count)) {
		crc ^= byte;
		crc = (crc >> 4) ^ c_hxesp_boot_crc_table[crc & 15u];
		crc = (crc >> 4) ^ c_hxesp_boot_crc_table[crc & 15u];
	}
	return ~crc;
}
