// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#if !defined ESP_PLATFORM
#error hxesp_boot_platform_freertos.cpp implements ESP-IDF only.
#endif

#include <hx/hxutility.h>

#include "hxesp_boot.hpp"
#include "hxesp_boot_platform.hpp"
#include "hxesp_boot_port.hpp"
#include "hxesp_sdk.hpp"

#include "esp_app_desc.h"
#include "esp_partition.h"

#if !CONFIG_IDF_TARGET_ESP32C6
#error hxesp_boot_platform_freertos.cpp implements the ESP32-C6 only.
#endif

size_t hxesp_boot_flash_read(size_t offset, void* bytes, size_t count) {
	const esp_partition_t* const gold_partition = esp_partition_find_first(
		static_cast<esp_partition_type_t>(c_hxesp_sdk_partition_type),
		static_cast<esp_partition_subtype_t>(c_hxesp_sdk_partition_subtype_gold), hxnil);
	hxassertf(gold_partition != hxnull, "hxesp_boot_flash_read: No gold partition.");
	hxassertf(offset <= gold_partition->size, "hxesp_boot_flash_read: Offset %u past the slot.",
		static_cast<unsigned int>(offset));
	count = hxmin<size_t>(count, gold_partition->size - offset);
	const esp_err_t result = esp_partition_read(gold_partition, offset, bytes, count);
	return result == ESP_OK ? count : 0u;
}

void hxesp_boot_launch(const hxesp_boot_image_header& header) {
	hxesp_sdk_launch(header);
}

hxesp_boot_memory hxesp_boot_memory_map(void) {
	// hxesp_boot runs in the slice at the top of the client region and an image
	// may use the rest of it.
	const uintptr_t client_region = reinterpret_cast<uintptr_t>(hxesp_sdk_client_region);
	hxesp_boot_memory boot_memory = {
		"esp32c6",
		static_cast<uint32_t>(client_region),
		static_cast<uint32_t>(client_region + HXESP_SDK_CLIENT_REGION_SIZE - HXESP_SDK_BOOT_SIZE),
		{ }
	};

	::memcpy(boot_memory.hxesp_sdk_hash, esp_app_get_description()->app_elf_sha256,
		sizeof boot_memory.hxesp_sdk_hash);
	return boot_memory;
}

extern "C" void hxesp_sdk_client_main(void) {
	hxesp_boot_port_open();
	hxesp_boot_main();

	// No image was launched.
	hxesp_boot_port_flush();
}
