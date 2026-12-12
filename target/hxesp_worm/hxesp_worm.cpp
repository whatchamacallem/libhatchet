// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.
//
// hxesp_worm is a TFTP server that keeps files on the TF card of an
// ESP32-C6-LCD-1.3. Each file is written once and read many times, and the
// device has no way to delete or change one. hxesp_worm_store.hpp describes
// the commit records that let a host check them. It is a demo of tftp and
// wireguard-tools on Ubuntu reaching the device. TFTP runs in a WireGuard
// tunnel carried by Wi-Fi. The host and device agree on the tunnel's preshared
// key with ML-KEM-768. hxesp_boot launches it as a client of hxesp_sdk. Each
// step of its start is a testcase in hxesp_boot's TAP document on the debug
// USB. Level 3.

#if !defined ESP_PLATFORM
#error hxesp_worm.cpp implements ESP-IDF only.
#endif

#include <hx/hxarray.hpp>

#include "hxesp_boot_port.hpp"
#include "hxesp_sdk.hpp"
#include "hxesp_sdk_card.hpp"
#include "hxesp_worm_file_server.hpp"
#include "hxesp_worm_preshared_key.hpp"
#include "hxesp_worm_screen.hpp"
#include "hxesp_worm_store.hpp"
#include "hxesp_worm_tunnel.hpp"
#include "hxesp_worm_wifi_link.hpp"
#include "hxtap_producer.hpp"

#include <stdio.h>

#include "driver/sdspi_host.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "lwip/sys.h"
#include "lwip/tcpip.h"

extern "C" {
#include "wireguard-platform.h"
}

#if !CONFIG_IDF_TARGET_ESP32C6
#error hxesp_worm.cpp implements the ESP32-C6 only.
#endif

// With core locking tcpip_callback_wait runs its function on the calling task.
#if LWIP_TCPIP_CORE_LOCKING
#error hxesp_worm requires LWIP_TCPIP_CORE_LOCKING=0.
#endif

#if !defined HXESP_WORM_CARD_CLOCK_PIN
#define HXESP_WORM_CARD_CLOCK_PIN 7
#endif

#if !defined HXESP_WORM_CARD_DATA_IN_PIN
// MOSI.
#define HXESP_WORM_CARD_DATA_IN_PIN 6
#endif

#if !defined HXESP_WORM_CARD_DATA_OUT_PIN
// MISO.
#define HXESP_WORM_CARD_DATA_OUT_PIN 5
#endif

#if !defined HXESP_WORM_CARD_SELECT_PIN
#define HXESP_WORM_CARD_SELECT_PIN 4
#endif

static_assert(__COUNTER__ == 0);
namespace {

// The store has at most one file open, and a commit record opens after the
// file it records has closed.
constexpr int c_card_file_count = 1;

uint16_t s_screen_frame_count;

hxesp_worm_store s_store;

// Called before each frame is drawn. Row 2 has the number of commit records and
// the start of the chain, in green while the store takes writes and in red
// once it does not.
void hxesp_screen_frame(hxesp_worm_screen& screen) {
	screen.print(0, 0, 0x07u, "hxesp_worm%5u", static_cast<unsigned int>(s_screen_frame_count++));
	const hxesp_worm_store_summary store_summary = s_store.summary();
	screen.print(2, 0, store_summary.writable ? 0x02u : 0x01u, "%6u %08x",
		static_cast<unsigned int>(store_summary.record_count),
		static_cast<unsigned int>(store_summary.chain_prefix));
}

hxesp_worm_screen s_screen(hxesp_screen_frame);
hxesp_worm_wifi_link s_wifi_link;
hxesp_worm_tunnel s_tunnel;
hxesp_worm_preshared_key s_preshared_key(s_tunnel);

bool s_card_mounted;
bool s_store_started;

bool s_host_authenticated;

// Returns the result of calling `callable` on lwIP's thread.
template<typename callable_t>
bool hxesp_lwip_call(callable_t&& callable) {
	bool result = false;
	auto call = [&] { result = callable(); };
	const err_t wait_error = tcpip_callback_wait([](void* callback_context) {
		(*static_cast<decltype(call)*>(callback_context))();
	}, &call);
	return wait_error == ERR_OK && result;
}

// Starts the SPI bus that the screen shares with the card. The second row shows
// red, blue and green, each on its complement, color ^ 7.
bool hxesp_screen_start(void) {
	spi_bus_config_t bus_settings = {};
	bus_settings.mosi_io_num = HXESP_WORM_CARD_DATA_IN_PIN;
	bus_settings.miso_io_num = HXESP_WORM_CARD_DATA_OUT_PIN;
	bus_settings.sclk_io_num = HXESP_WORM_CARD_CLOCK_PIN;
	bus_settings.quadwp_io_num = -1;
	bus_settings.quadhd_io_num = -1;
	TAP_CHECK(spi_bus_initialize(SDSPI_DEFAULT_HOST, &bus_settings, SDSPI_DEFAULT_DMA) == ESP_OK);
	TAP_CHECK(s_screen.start());
	s_screen.print(1, 0, 0x61u, "red");
	s_screen.print(1, 4, 0x34u, "blue");
	s_screen.print(1, 9, 0x52u, "green");
	return true;
}

// hxesp_sdk mounts the card and keeps its driver to itself.
bool hxesp_card_mount(void) {
	TAP_CHECK(hxesp_sdk_card_mount(HXESP_WORM_CARD_SELECT_PIN, c_card_file_count));
	s_card_mounted = true;
	return true;
}

// Fails when one of the last two commit records is wrong, a file of theirs is
// wrong or missing, or a record is missing. The store then takes no writes, and
// the rest of the tests still run.
bool hxesp_store_start(void) {
	TAP_CHECK(s_card_mounted);
	s_store_started = true;
	// The time grows with the logarithm of the record count, and with the
	// size of the last manifest when its archive has not come.
	const u32_t start_time = sys_now();
	const bool store_writable = s_store.start();
	const u32_t start_milliseconds = sys_now() - start_time;
	hxarray<char, HX_MAX_LINE> comment_line;
	int line_length = ::snprintf(comment_line.data(),
		static_cast<size_t>(comment_line.size_bytes()), "# records %u in %u ms chain ",
		static_cast<unsigned int>(s_store.record_count()),
		static_cast<unsigned int>(start_milliseconds));
	// The hex digits and the newline are written by hand, so the length is
	// checked once against all of them.
	TAP_CHECK(line_length > 0
		&& static_cast<hxsize_t>(line_length) + 2u * c_hxesp_worm_sha256_size + 1u
			<= comment_line.size());
	static const char c_hex_digits[] = "0123456789abcdef";
	for(hxsize_t byte_index = 0; byte_index < c_hxesp_worm_sha256_size; ++byte_index) {
		const uint8_t chain_byte = s_store.chain()[byte_index];
		comment_line[line_length++] = c_hex_digits[chain_byte >> 4];
		comment_line[line_length++] = c_hex_digits[chain_byte & 0x0fu];
	}
	comment_line[line_length++] = '\n';
	hxesp_boot_port_write(comment_line.data(), static_cast<size_t>(line_length));
	return store_writable;
}

// esp_netif takes its index into each netif's client_data in the callback of
// the tcpip_init it calls, so lwIP is started only through it.
bool hxesp_network_start(void) {
	return esp_netif_init() == ESP_OK;
}

bool hxesp_wifi_link_start(void) {
	TAP_CHECK(s_wifi_link.start());
	esp_netif_ip_info_t address_info;
	wifi_ap_record_t network_record;
	wifi_phy_mode_t physical_mode;
	TAP_CHECK(esp_netif_get_ip_info(esp_netif_get_default_netif(), &address_info) == ESP_OK);
	TAP_CHECK(esp_wifi_sta_get_ap_info(&network_record) == ESP_OK);
	TAP_CHECK(esp_wifi_sta_get_negotiated_phymode(&physical_mode) == ESP_OK);
	hxarray<char, HX_MAX_LINE> comment_line;
	const int line_length = ::snprintf(comment_line.data(),
		static_cast<size_t>(comment_line.size_bytes()),
		"# " IPSTR " authmode %d phymode %d channel %d rssi %d\n", IP2STR(&address_info.ip),
		static_cast<int>(network_record.authmode), static_cast<int>(physical_mode),
		network_record.primary, network_record.rssi);
	hxassertf(line_length > 0 && line_length < comment_line.size(), "hxesp_wifi_link_start");
	hxesp_boot_port_write(comment_line.data(), static_cast<size_t>(line_length));
	return true;
}

bool hxesp_tunnel_start(void) {
	return hxesp_lwip_call([] { return s_tunnel.start(); });
}

bool hxesp_preshared_key_start(void) {
	return hxesp_lwip_call([] { return s_preshared_key.start(); });
}

bool hxesp_file_server_start(void) {
	TAP_CHECK(s_store_started);
	return hxesp_lwip_call([] { return hxesp_worm_file_server_start(s_tunnel, s_store); });
}

// The PC host that programmed the device plays the host.
bool hxesp_host_authenticate(void) {
	s_host_authenticated = s_preshared_key.wait_signed();
	return s_host_authenticated;
}

bool hxesp_preshared_key_confirm(void) {
	TAP_CHECK(s_host_authenticated);
	return s_preshared_key.wait_confirmed();
}

} // namespace

extern "C" void wireguard_random_bytes(void* random_bytes, size_t byte_count) {
	esp_fill_random(random_bytes, byte_count);
}

extern "C" void hxesp_sdk_client_main(void) {
	hxesp_boot_port_open();
	hxinit();

	bool passed = true;
	TAP_TEST_CASE(hxesp_screen_start);
	TAP_TEST_CASE(hxesp_card_mount);
	TAP_TEST_CASE(hxesp_store_start);
	TAP_TEST_CASE(hxesp_network_start);
	TAP_TEST_CASE(hxesp_wifi_link_start);
	TAP_TEST_CASE(hxesp_tunnel_start);
	TAP_TEST_CASE(hxesp_preshared_key_start);
	TAP_TEST_CASE(hxesp_file_server_start);
	TAP_TEST_CASE(hxesp_host_authenticate);
	TAP_TEST_CASE(hxesp_preshared_key_confirm);

	hxarray<char, HX_MAX_LINE> comment_line;
	const int line_length = ::snprintf(comment_line.data(),
		static_cast<size_t>(comment_line.size_bytes()),
		"# free heap %u\n", static_cast<unsigned int>(esp_get_free_heap_size()));
	hxassertf(line_length > 0 && line_length < comment_line.size(),
		"hxesp_sdk_client_main");
	hxesp_boot_port_write(comment_line.data(), static_cast<size_t>(line_length));

	// hxesp_boot leaves its TAP document open for the program it launches. The
	// plan ends the document and has hxesp_boot's server exit and free the tty.
	TAP_TEST_PLAN();
	hxesp_boot_port_flush();
}

void hxtap_test_write(const char* text, size_t count) {
	hxesp_boot_port_write(text, count);
}
