// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.
//
// The entry of every client of hxesp_sdk. hxesp_sdk has zeroed the client's
// bss.

#include <hx/hxrange.hpp>

#include "hxesp_sdk.hpp"

// The linker script places .preinit_array and .init_array between these.
extern "C" void (* const hxesp_sdk_client_init_array_begin[])(void);
extern "C" void (* const hxesp_sdk_client_init_array_end[])(void);

void hxesp_sdk_client_start(void) {
	for(void (* const init_function)(void) : hxmake_range(hxesp_sdk_client_init_array_begin,
			hxesp_sdk_client_init_array_end)) {
		init_function();
	}
	hxesp_sdk_client_main();
}
