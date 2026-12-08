// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.
//
// Hardware facts are from ESP-IDF v6.1.1.
//
// hxesp_sdk does not link libhatchet. HX_HARDENING_MODE_NONE leaves its
// templates nothing to link.

#include <hx/hxexpected.hpp>

#include "hxesp_sdk.hpp"

#include "driver/usb_serial_jtag.h"
#include "esp32c6/rom/rtc.h"
#include "esp_app_desc.h"
#include "esp_heap_caps_init.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "hal/usb_serial_jtag_ll.h"

// ESP-IDF locks the PMP at boot. With memory protection the RX part of HP SRAM
// can't be written and the RW part can't execute until reset, so no client can
// run from R, which is in the RW part. ESP-TEE runs the application in user
// mode.
#if CONFIG_ESP_SYSTEM_MEMPROT || CONFIG_SECURE_ENABLE_TEE
#error hxesp_sdk requires CONFIG_ESP_SYSTEM_MEMPROT=n and CONFIG_SECURE_ENABLE_TEE=n.
#endif
namespace {

constexpr const char* c_hxesp_sdk_log_tag = "hxesp_sdk";

// header_crc covers the header from target on.
constexpr size_t c_hxesp_sdk_header_fields_offset = offsetof(hxesp_boot_image_header, target);
constexpr uint32_t c_hxesp_sdk_header_fields_size
	= static_cast<uint32_t>(sizeof(hxesp_boot_image_header) - c_hxesp_sdk_header_fields_offset);

// How long the host is silent before hxesp_sdk disconnects from USB. This
// doubles each time, as a sleeping host is silent too, until the host has been
// heard for a while.
constexpr uint32_t c_hxesp_sdk_usb_silent_seconds = 10u;
constexpr uint32_t c_hxesp_sdk_usb_heard_seconds = 30u;

constexpr char c_hxesp_sdk_target[sizeof(hxesp_boot_image_header::target)] = "esp32c6";

// esp_restart on the C6 resets CPU 0 alone, which clears no SRAM. The
// bootloader then loads hxesp_sdk's sections again, but not .noinit, which is
// NOLOAD.
__NOINIT_ATTR hxesp_boot_image_header s_launch_record;

// Windows leaves a port alone after its device does not answer, until the
// device disconnects. This does what unplugging the board would. It pulls D+ and
// D- down for a second and resets the USB Serial/JTAG controller, which turns
// the pull-up on again.
class hxesp_sdk_usb_monitor {
public:
	// Called each second.
	void check(void) {
		if(m_disconnected_) {
			const uint32_t enabled_interrupts = usb_serial_jtag_ll_get_intr_ena_status();
			usb_serial_jtag_ll_reset_register();
			usb_serial_jtag_ll_ena_intr_mask(enabled_interrupts);
			m_disconnected_ = false;
		}
		else if(usb_serial_jtag_is_connected()) {
			m_silent_seconds_ = 0u;
			if(++m_heard_seconds_ == c_hxesp_sdk_usb_heard_seconds) {
				m_silent_limit_ = c_hxesp_sdk_usb_silent_seconds;
			}
		}
		else if(++m_silent_seconds_ >= m_silent_limit_) {
			usb_serial_jtag_pull_override_vals_t pull_down = {};
			pull_down.dp_pd = true;
			pull_down.dm_pd = true;
			usb_serial_jtag_ll_phy_enable_pull_override(&pull_down);
			m_silent_limit_ *= 2u;
			m_silent_seconds_ = 0u;
			m_heard_seconds_ = 0u;
			m_disconnected_ = true;
		}
	}

private:
	uint32_t m_silent_limit_ = c_hxesp_sdk_usb_silent_seconds;
	uint32_t m_silent_seconds_ = 0u;
	uint32_t m_heard_seconds_ = 0u;
	bool m_disconnected_ = false;
};

hxesp_sdk_usb_monitor s_usb_monitor;

// Returns whether magic and header_crc are correct.
bool hxesp_header_valid(const hxesp_boot_image_header& header) {
	return header.magic == c_hxesp_boot_image_magic
		&& header.header_crc == esp_rom_crc32_le(0u, reinterpret_cast<const uint8_t*>(&header)
			+ c_hxesp_sdk_header_fields_offset, c_hxesp_sdk_header_fields_size);
}

// Returns the header of hxesp_boot after loading its payload. Its slot holds the
// header at offset 0 and the payload after it.
hxexpected<hxesp_boot_image_header> hxesp_boot_load(void) {
	uint8_t* const boot = hxesp_sdk_client_region + HXESP_SDK_CLIENT_REGION_SIZE
		- HXESP_SDK_BOOT_SIZE;
	const esp_partition_t* const slot = esp_partition_find_first(
		static_cast<esp_partition_type_t>(c_hxesp_sdk_partition_type),
		static_cast<esp_partition_subtype_t>(c_hxesp_sdk_partition_subtype_boot), hxnull);
	hxexpected<hxesp_boot_image_header> header(false);
	const char* failure = hxnull;
	if(slot == hxnull) {
		failure = "no slot";
	}
	else if(esp_partition_read(slot, 0u, &*header, sizeof *header) != ESP_OK) {
		failure = "header not read";
	}
	else if(!hxesp_header_valid(*header)) {
		failure = "header not valid";
	}
	else if(::memcmp(header->target, c_hxesp_sdk_target, sizeof header->target) != 0) {
		failure = "target not esp32c6";
	}
	else if(header->load_address != reinterpret_cast<uintptr_t>(boot)) {
		failure = "load address not hxesp_boot's";
	}
	else if(header->payload_size > header->image_size
			|| header->image_size > HXESP_SDK_BOOT_SIZE) {
		failure = "size not hxesp_boot's";
	}
	else if(header->entry_address - header->load_address >= header->payload_size) {
		failure = "entry outside the payload";
	}
	else if(::memcmp(header->hxesp_sdk_hash, esp_app_get_description()->app_elf_sha256,
			sizeof header->hxesp_sdk_hash) != 0) {
		failure = "linked against another hxesp_sdk";
	}
	else if(esp_partition_read(slot, sizeof *header, boot, header->payload_size) != ESP_OK) {
		failure = "payload not read";
	}
	else if(esp_rom_crc32_le(0u, boot, header->payload_size) != header->payload_crc) {
		failure = "payload not verified";
	}
	if(failure != hxnull) {
		// The log goes to UART0.
		ESP_LOGE(c_hxesp_sdk_log_tag, "hxesp_boot slot: %s. R is at %p.", failure,
			static_cast<void*>(hxesp_sdk_client_region));
		header.reset();
	}
	return header;
}

} // namespace

// The ROM loads the bootloader at every reset. A link time assert keeps R
// below it.
alignas(16) __NOINIT_ATTR uint8_t hxesp_sdk_client_region[HXESP_SDK_CLIENT_REGION_SIZE];

void hxesp_sdk_launch(const hxesp_boot_image_header& header) {
	assert(header.load_address >= reinterpret_cast<uintptr_t>(hxesp_sdk_client_region)
		&& header.load_address + header.image_size <= reinterpret_cast<uintptr_t>(
			hxesp_sdk_client_region + HXESP_SDK_CLIENT_REGION_SIZE - HXESP_SDK_BOOT_SIZE));
	s_launch_record = header;

	// Keeps the ROM's boot messages out of the TAP document. LP_AON_STORE4
	// keeps the setting until power-on, so app_main clears it.
	rtc_suppress_rom_log();
	esp_restart();
}

extern "C" void app_main(void) {
	// The ROM logs the reset after a crash. Both halves of LP_AON_STORE4 hold
	// the XTAL frequency, so bits 0 and 16 are cleared together.
	REG_CLR_BIT(LP_AON_STORE4_REG, RTC_DISABLE_ROM_LOG);

	esp_timer_create_args_t usb_timer_settings = {};
	usb_timer_settings.callback = [](void* callback_context) {
		static_cast<hxesp_sdk_usb_monitor*>(callback_context)->check();
	};
	usb_timer_settings.arg = &s_usb_monitor;
	esp_timer_handle_t usb_timer = hxnull;
	ESP_ERROR_CHECK(esp_timer_create(&usb_timer_settings, &usb_timer));
	ESP_ERROR_CHECK(esp_timer_start_periodic(usb_timer, 1000000u));

	// A launch record is used once. A crash or reset of the image it launched
	// returns to hxesp_boot.
	hxexpected<hxesp_boot_image_header> header(!hxesp_header_valid(s_launch_record),
		s_launch_record);
	s_launch_record.magic = 0u;
	const bool launched = header.has_value();
	if(!launched) {
		header = hxesp_boot_load();
	}
	if(!header) {
		// Idles instead of resetting into the same failure.
		return;
	}

	uint8_t* const load = reinterpret_cast<uint8_t*>(header->load_address);
	::memset(load + header->payload_size, 0, header->image_size - header->payload_size);

	if(launched) {
		// The rest of R is heap while the image runs. heap_caps_add_region
		// takes the caps of the region the start is in.
		const uintptr_t image_end = header->load_address + header->image_size;
		const intptr_t heap_begin = static_cast<intptr_t>((image_end + 15u) & ~uintptr_t{15u});
		const intptr_t region_end = reinterpret_cast<intptr_t>(hxesp_sdk_client_region
			+ HXESP_SDK_CLIENT_REGION_SIZE);
		ESP_ERROR_CHECK(heap_caps_add_region(heap_begin, region_end));
	}

	// The C6 caches flash only, so HP SRAM needs no cache maintenance.
	// Zifencei is in the C6 -march.
	asm volatile("fence.i" : : : "memory");

	void (*const entry)(void) = reinterpret_cast<void (*)(void)>(header->entry_address);
	entry();
}
