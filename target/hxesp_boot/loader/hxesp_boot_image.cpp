// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include "hxesp_boot_image.hpp"
#include "hxesp_boot_crc.hpp"

bool hxesp_boot_image_header::loadable(const hxesp_boot_memory& memory) const {
	hxassertf(memory.ram_begin <= memory.ram_end, "hxesp_boot_memory window");

	// The names are NUL padded.
	const bool target_matches = ::memcmp(target, memory.target, sizeof target) == 0;
	const bool image_fits = payload_size != 0u && payload_size <= image_size
		&& load_address >= memory.ram_begin && load_address <= memory.ram_end
		&& image_size <= memory.ram_end - load_address;
	const bool entry_inside = entry_address >= load_address
		&& entry_address - load_address < payload_size;
	const bool hxesp_sdk_matches = ::memcmp(hxesp_sdk_hash, memory.hxesp_sdk_hash,
		sizeof hxesp_sdk_hash) == 0;
	return target_matches && image_fits && entry_inside && hxesp_sdk_matches;
}

bool hxesp_boot_image_header::valid(void) const {
	// header_crc covers header bytes 8 to 51, which start at target.
	const size_t offset = offsetof(hxesp_boot_image_header, target);
	return magic == c_hxesp_boot_image_magic
		&& header_crc == hxesp_boot_crc32(reinterpret_cast<const char*>(this) + offset,
			sizeof *this - offset);
}

bool hxesp_boot_image_header::verified(void) const {
	return payload_crc == hxesp_boot_crc32(reinterpret_cast<const void*>(load_address),
		payload_size);
}
