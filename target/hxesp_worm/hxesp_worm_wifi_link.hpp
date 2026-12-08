#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The IP link under the tunnel, as a Wi-Fi station. Level 1.

#include <hx/libhatchet.h>

#include "esp_event.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#if !defined HXESP_WORM_WIFI_PASSWORD
#error HXESP_WORM_WIFI_PASSWORD is not set.
#endif

#if !defined HXESP_WORM_WIFI_SSID
#error HXESP_WORM_WIFI_SSID is not set.
#endif

// Must be static, as it joins again whenever it is disconnected.
class hxesp_worm_wifi_link {
public:
	// Returns whether the device joined the network and was given an address
	// within 20 seconds. Called once on the main task after `esp_netif_init`.
	hxattr_nodiscard bool start(void);

private:
	static void event_(void* callback_context_, esp_event_base_t event_base_,
		int32_t event_identifier_, void* event_data_);

	StaticSemaphore_t m_address_storage_ = { };
	SemaphoreHandle_t m_address_semaphore_ = hxnull;
};
