#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// What hxesp_sdk shares with its clients, hxesp_boot and hxesp_worm. hxesp_sdk
// is the factory app. A client is a RAM image linked against hxesp_sdk's
// addresses that runs in the client region R.

#include "hxesp_boot_image.hpp"

#if !defined HXESP_SDK_CLIENT_REGION_SIZE || !defined HXESP_SDK_BOOT_SIZE
#error HXESP_SDK_CLIENT_REGION_SIZE and HXESP_SDK_BOOT_SIZE come from hxesp_sdk/CMakeLists.txt.
#endif

// The custom partition type of the slots in each board's partitions.csv.
hxinline_constexpr uint8_t c_hxesp_sdk_partition_type = 0x40u;

// The slot hxesp_sdk loads hxesp_boot from.
hxinline_constexpr uint8_t c_hxesp_sdk_partition_subtype_boot = 0x00u;

// The slot hxesp_boot launches when no image is served over USB.
hxinline_constexpr uint8_t c_hxesp_sdk_partition_subtype_gold = 0x01u;

extern "C" {

// R. Nothing initializes it, so it survives esp_restart. hxesp_boot runs in its
// last HXESP_SDK_BOOT_SIZE bytes and an image is loaded below them.
extern uint8_t hxesp_sdk_client_region[HXESP_SDK_CLIENT_REGION_SIZE];

// Saves a valid header of an image below hxesp_boot in R whose payload is at
// its load address and restarts. hxesp_sdk then zeroes the image's bss, adds
// the rest of R to the heap and enters the image once.
hxattr_noreturn void hxesp_sdk_launch(const hxesp_boot_image_header& header_);

// Each client defines it. It is called on hxesp_sdk's main task after the
// client's constructors.
void hxesp_sdk_client_main(void);

// The entry of a client.
void hxesp_sdk_client_start(void);

} // extern "C"
