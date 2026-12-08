#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// A request to the host is one TAP comment line, so the tty log stays a TAP
// stream, and its reply is one binary frame. One request is outstanding at a
// time and is repeated when no reply arrives, so every operation is idempotent
// and the port buffer is the only flow control.

#include <hx/hxexpected.hpp>

#include "hxesp_boot_port.hpp"

#if !defined HXESP_BOOT_LINK_ATTEMPTS
#define HXESP_BOOT_LINK_ATTEMPTS 3u
#endif

// The largest reply payload in bytes. A port buffer less the 8 byte head and
// 4 byte CRC of a frame.
#define HXESP_BOOT_LINK_CHUNK (HXESP_BOOT_PORT_BUFFER_SIZE - 12u)

#define HXESP_BOOT_LINK_NAME_MAX 63u

#if !defined HXESP_BOOT_LINK_TIMEOUT_MS
#define HXESP_BOOT_LINK_TIMEOUT_MS 250u
#endif

enum hxesp_boot_link_status : uint8_t {
	hxesp_boot_link_status_ok,
	hxesp_boot_link_status_not_found,
	hxesp_boot_link_status_bad_request,
	hxesp_boot_link_status_io_error,
	// No valid reply arrived. Never sent by the host.
	hxesp_boot_link_status_no_server
};

// Returns the payload size of the reply to one request or its status after its
// retries.
hxattr_nodiscard hxexpected<size_t, hxesp_boot_link_status> hxesp_boot_link_call(void* reply_,
	size_t reply_capacity_, const char* format_, ...) hxattr_printf(3, 4);
