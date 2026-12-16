// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include <hx/hxutility.h>

#include "hxesp_worm_wifi_link.hpp"

#include "esp_netif.h"
#include "esp_wifi.h"

namespace {

// Joining takes a few seconds and DHCP a few more. hxesp_boot's server takes 60
// seconds of silence for a crash.
constexpr uint32_t c_wifi_link_wait_milliseconds = 20000u;

} // namespace

void hxesp_worm_wifi_link::event_(void* callback_context, esp_event_base_t event_base,
		int32_t event_identifier, void* event_data) {
	(void)event_identifier; (void)event_data;
	if(event_base == IP_EVENT) {
		xSemaphoreGive(static_cast<hxesp_worm_wifi_link*>(callback_context)->m_address_semaphore_);
		return;
	}
	const esp_err_t connect_result = esp_wifi_connect();
	hxassertf(connect_result == ESP_OK, "esp_wifi_connect %d", connect_result);
	(void)connect_result;
}

bool hxesp_worm_wifi_link::start(void) {
	m_address_semaphore_ = xSemaphoreCreateBinaryStatic(&m_address_storage_);
	if(esp_event_loop_create_default() != ESP_OK
			|| esp_netif_create_default_wifi_sta() == hxnil) {
		return false;
	}

	const wifi_init_config_t wifi_settings = WIFI_INIT_CONFIG_DEFAULT();
	if(esp_wifi_init(&wifi_settings) != ESP_OK
			|| esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_START, event_, this) != ESP_OK
			|| esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, event_, this)
				!= ESP_OK
			|| esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event_, this) != ESP_OK) {
		return false;
	}

	wifi_config_t station_settings = {};
	static_assert(sizeof HXESP_WORM_WIFI_SSID <= sizeof station_settings.sta.ssid + 1u,
		"HXESP_WORM_WIFI_SSID is too long.");
	static_assert(sizeof HXESP_WORM_WIFI_PASSWORD <= sizeof station_settings.sta.password,
		"HXESP_WORM_WIFI_PASSWORD is too long.");
	::memcpy(station_settings.sta.ssid, HXESP_WORM_WIFI_SSID, sizeof HXESP_WORM_WIFI_SSID - 1u);
	::memcpy(station_settings.sta.password, HXESP_WORM_WIFI_PASSWORD,
		sizeof HXESP_WORM_WIFI_PASSWORD - 1u);
	// Modem sleep would have the access point hold the host's packets for the
	// next beacon whenever the device dozes, as it does while the card is busy.
	if(esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK
			|| esp_wifi_set_config(WIFI_IF_STA, &station_settings) != ESP_OK
			|| esp_wifi_start() != ESP_OK
			|| esp_wifi_set_ps(WIFI_PS_NONE) != ESP_OK) {
		return false;
	}
	return xSemaphoreTake(m_address_semaphore_, pdMS_TO_TICKS(c_wifi_link_wait_milliseconds))
		== pdTRUE;
}
