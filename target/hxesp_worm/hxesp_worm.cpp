// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.
//
// hxesp_worm is a TFTP server that keeps files on the TF card of an
// ESP32-C6-LCD-1.3. It is a demo of tftp and wireguard-tools on Ubuntu
// reaching the device. TFTP runs in a WireGuard tunnel carried by Wi-Fi. The
// host and device agree on the tunnel's preshared key with ML-KEM-768.
// hxesp_boot launches it as a client of hxesp_sdk. Each step of its start is a
// testcase in hxesp_boot's TAP document on the debug USB. Level 3.

#if !defined ESP_PLATFORM
#error hxesp_worm.cpp implements ESP-IDF only.
#endif

#include <hx/hxarray.hpp>

#include "hxesp_boot_port.hpp"
#include "hxesp_sdk.hpp"
#include "hxesp_worm_file_server.hpp"
#include "hxesp_worm_preshared_key.hpp"
#include "hxesp_worm_screen.hpp"
#include "hxesp_worm_tunnel.hpp"
#include "hxesp_worm_wifi_link.hpp"
#include "hxtap_producer.hpp"

#include <stdio.h>

#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_vfs_fat.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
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

// The file server has at most one file open.
constexpr int c_card_file_count = 1;

uint16_t s_screen_frame_count;

// Called before each frame is drawn.
void hxesp_screen_frame(hxesp_worm_screen& screen) {
	screen.print(0, 0, 0x07u, "hxesp_worm%5u", static_cast<unsigned int>(s_screen_frame_count++));
}

hxesp_worm_screen s_screen(hxesp_screen_frame);
hxesp_worm_wifi_link s_wifi_link;
hxesp_worm_tunnel s_tunnel;
hxesp_worm_preshared_key s_preshared_key(s_tunnel);

bool s_card_mounted;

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

bool hxesp_card_mount(void) {
	const sdmmc_host_t host_settings = SDSPI_HOST_DEFAULT();
	sdspi_device_config_t device_settings = SDSPI_DEVICE_CONFIG_DEFAULT();
	device_settings.gpio_cs = static_cast<gpio_num_t>(HXESP_WORM_CARD_SELECT_PIN);

	esp_vfs_fat_mount_config_t mount_settings = VFS_FAT_MOUNT_DEFAULT_CONFIG();
	mount_settings.max_files = c_card_file_count;

	sdmmc_card_t* mounted_card = hxnil;
	TAP_CHECK(esp_vfs_fat_sdspi_mount(HXESP_WORM_CARD_ROOT, &host_settings, &device_settings,
		&mount_settings, &mounted_card) == ESP_OK);
	s_card_mounted = true;
	return true;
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
	TAP_CHECK(s_card_mounted);
	return hxesp_lwip_call([] { return hxesp_worm_file_server_start(s_tunnel); });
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
