// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include <hx/hxarray.hpp>
#include <hx/hxvector.hpp>

#include "hxesp_boot_link.hpp"
#include "hxesp_boot_crc.hpp"

#include <stdio.h>

namespace {

constexpr uint16_t c_hxesp_boot_link_magic = 0x4c48u;

class hxesp_boot_link_header {
public:
	uint16_t magic;
	uint16_t sequence;
	uint16_t status;
	uint16_t payload_size;
};

static_assert(sizeof(hxesp_boot_link_header) == 8u, "hxesp_boot_link_header is sent");

uint16_t s_link_sequence;

} // namespace

hxexpected<size_t, hxesp_boot_link_status> hxesp_boot_link_call(void* reply, size_t reply_capacity,
		const char* format, ...) {
	hxassertf(reply != hxnull && format != hxnull, "hxesp_boot_link_call null");

	// The longest operation is "read", a name and two size_t in hex.
	constexpr size_t operation_capacity = 5u + HXESP_BOOT_LINK_NAME_MAX
		+ 2u * (1u + 2u * sizeof(size_t)) + 1u;
	hxarray<char, operation_capacity> operation;
	va_list args; // NOLINT(cppcoreguidelines-init-variables)
	va_start(args, format);
	const int operation_size = ::vsnprintf(operation.data(),
		static_cast<size_t>(operation.size_bytes()), format, args);
	va_end(args);
	hxassertf(operation_size > 0 && operation_size < operation.size(), "hxlink %s", format);
	(void)operation_size;

	for(uint32_t attempt = 0u; attempt < HXESP_BOOT_LINK_ATTEMPTS && hxesp_boot_port_connected();
			++attempt) {
		// The line is "# hxlink ssss operation cccccccc\n". The CRC is of the
		// text from the sequence on.
		constexpr char prefix[] = "# hxlink ";
		constexpr size_t prefix_size = sizeof prefix - 1u;
		const uint16_t sequence = s_link_sequence++;
		hxarray<char, prefix_size + 5u + operation_capacity + 10u> line;
		const size_t text_size = static_cast<size_t>(::snprintf(line.data(),
			static_cast<size_t>(line.size_bytes()), "%s%04x %s", prefix,
			static_cast<unsigned int>(sequence), operation.data()));
		const uint32_t request_crc = hxesp_boot_crc32(line.data() + prefix_size,
			text_size - prefix_size);
		const size_t crc_size = static_cast<size_t>(::snprintf(line.data() + text_size,
			static_cast<size_t>(line.size_bytes()) - text_size, " %08x\n",
			static_cast<unsigned int>(request_crc)));
		hxesp_boot_port_write(line.data(), text_size + crc_size);

		// Slides over the bytes received until it holds the reply's header.
		hxvector<uint8_t, hxsizeof<hxesp_boot_link_header>()> window;
		for(;;) {
			const hxsize_t window_size = window.size();
			window.resize(window.capacity());
			const size_t wanted = static_cast<size_t>(window.size() - window_size);
			if(hxesp_boot_port_read(window.data() + window_size, wanted,
					HXESP_BOOT_LINK_TIMEOUT_MS) != wanted) {
				break;
			}
			hxesp_boot_link_header header;
			::memcpy(&header, window.data(), sizeof header);
			const size_t payload_size = header.payload_size;
			if(header.magic != c_hxesp_boot_link_magic || header.sequence != sequence
					|| payload_size > reply_capacity || payload_size > HXESP_BOOT_LINK_CHUNK) {
				window.erase(window.begin());
				continue;
			}
			uint32_t reply_crc = 0u;
			if(hxesp_boot_port_read(reply, payload_size, HXESP_BOOT_LINK_TIMEOUT_MS) != payload_size
					|| hxesp_boot_port_read(&reply_crc, sizeof reply_crc,
						HXESP_BOOT_LINK_TIMEOUT_MS) != sizeof reply_crc) {
				break;
			}
			if(reply_crc == hxesp_boot_crc32(reply, payload_size,
					hxesp_boot_crc32(&header, sizeof header))) {
				hxassertf(header.status < hxesp_boot_link_status_no_server, "hxlink status %u",
					static_cast<unsigned int>(header.status));
				return hxexpected<size_t, hxesp_boot_link_status>(
					static_cast<hxesp_boot_link_status>(header.status), payload_size);
			}
			window.clear();
		}
	}
	return hxexpected<size_t, hxesp_boot_link_status>(hxesp_boot_link_status_no_server);
}
