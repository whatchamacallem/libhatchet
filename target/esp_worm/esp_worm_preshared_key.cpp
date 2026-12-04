// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include "esp_worm_preshared_key.hpp"
#include "esp_worm_tunnel.hpp"

#include <hx/hxutility.h>

#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lwip/udp.h"

extern "C" {
#include "crypto.h"
#include "fips202_kyber.h"

// mlkem-native under esp_worm_pqc_config.h. Returns 0 unless the key fails the
// check of FIPS 203 or the heap is out.
int esp_worm_kem_enc_derand(uint8_t* ciphertext, uint8_t* shared_secret,
	const uint8_t* encapsulation_key, const uint8_t* coins);

// mldsa-native under esp_worm_pqc_config.h. Returns 0 when the signature is
// good and the heap is not out.
int esp_worm_dsa_verify(const uint8_t* signature, size_t signature_size, const uint8_t* message,
	size_t message_size, const uint8_t* context, size_t context_size, const uint8_t* public_key);
}

namespace {

// How far the host's first exchange got, in order.
enum class esp_worm_first_exchange : uint8_t {
	waiting,
	refused,
	verified,
	mismatched,
	confirmed
};

// The FIPS 203 sizes of ML-KEM-768 and FIPS 204 sizes of ML-DSA-65.
constexpr u16_t c_encapsulation_key_size = 1184u;
constexpr u16_t c_ciphertext_size = 1088u;
constexpr size_t c_secret_size = 32u;
constexpr size_t c_signature_size = 3309u;

// The signature comes in three datagrams that each fit the tunnel's MTU.
constexpr u16_t c_signature_part_size = c_signature_size / 3u;
static_assert(c_signature_part_size * 3u == c_signature_size);
constexpr size_t c_signed_key_size = c_encapsulation_key_size + c_signature_size;

// The signature's context and the start of a confirm's SHA3-256. Keeps both
// from other uses of their keys.
constexpr char c_context[] = "esp_worm";
constexpr size_t c_context_size = sizeof c_context - 1u;

// The host's ML-DSA-65 key. The file holds 22 bytes of SubjectPublicKeyInfo
// and then the key.
const uint8_t c_signing_key[] = {
#embed ESP_WORM_SIGNING_KEY_FILE gnu::offset(22)
};
static_assert(sizeof c_signing_key == 1952u);

// An encapsulation key and then as much of its signature as has come.
uint8_t* s_signed_key;
size_t s_signed_key_received;

// The secret of the last ciphertext sent, until the host confirms it.
uint8_t s_pending_secret[c_secret_size];
bool s_secret_pending;

// Given once by the signature check and once by the confirm of the first
// exchange.
StaticSemaphore_t s_first_exchange_storage;
SemaphoreHandle_t s_first_exchange_semaphore;
esp_worm_first_exchange s_first_exchange;

void s_preshared_key_receive(void* receive_context, udp_pcb* udp_control, pbuf* message_buffer,
		const ip_addr_t* source_address, u16_t source_port) {
	(void)receive_context;
	// wireguard-lwip decrypts a packet into one pbuf.
	hxassertf(message_buffer->len == message_buffer->tot_len, "s_preshared_key_receive: Chain");
	const uint8_t* const message_bytes = static_cast<const uint8_t*>(message_buffer->payload);

	if(message_buffer->len == c_encapsulation_key_size) {
		// A new key replaces a partly received one.
		if(s_signed_key == hxnil) {
			s_signed_key = static_cast<uint8_t*>(::malloc(c_signed_key_size));
		}
		if(s_signed_key != hxnil) {
			::memcpy(s_signed_key, message_bytes, c_encapsulation_key_size);
			s_signed_key_received = c_encapsulation_key_size;
		}
	} else if(message_buffer->len == c_signature_part_size && s_signed_key != hxnil) {
		::memcpy(s_signed_key + s_signed_key_received, message_bytes, c_signature_part_size);
		s_signed_key_received += c_signature_part_size;
		if(s_signed_key_received == c_signed_key_size) {
			const bool verified = esp_worm_dsa_verify(s_signed_key + c_encapsulation_key_size,
				c_signature_size, s_signed_key, c_encapsulation_key_size,
				reinterpret_cast<const uint8_t*>(c_context), c_context_size, c_signing_key) == 0;
			if(s_first_exchange == esp_worm_first_exchange::waiting) {
				s_first_exchange = verified ? esp_worm_first_exchange::verified
					: esp_worm_first_exchange::refused;
				xSemaphoreGive(s_first_exchange_semaphore);
			}
			pbuf* ciphertext_buffer = hxnil;
			if(verified) {
				ciphertext_buffer = pbuf_alloc(PBUF_TRANSPORT, c_ciphertext_size, PBUF_RAM);
			}
			if(ciphertext_buffer != hxnil) {
				uint8_t coins[c_secret_size];
				esp_fill_random(coins, sizeof coins);
				s_secret_pending = esp_worm_kem_enc_derand(
					static_cast<uint8_t*>(ciphertext_buffer->payload), s_pending_secret,
					s_signed_key, coins) == 0;
				crypto_zero(coins, sizeof coins);
				if(s_secret_pending) {
					udp_sendto(udp_control, ciphertext_buffer, source_address, source_port);
				} else {
					crypto_zero(s_pending_secret, sizeof s_pending_secret);
				}
				pbuf_free(ciphertext_buffer);
			}
			::free(s_signed_key);
			s_signed_key = hxnil;
		}
	} else if(message_buffer->len == c_secret_size && s_secret_pending) {
		uint8_t confirm_input[c_context_size + c_secret_size];
		::memcpy(confirm_input, c_context, c_context_size);
		::memcpy(confirm_input + c_context_size, s_pending_secret, c_secret_size);
		uint8_t confirm[c_secret_size];
		sha3_256(confirm, confirm_input, sizeof confirm_input);
		crypto_zero(confirm_input, sizeof confirm_input);
		const bool matched = ::memcmp(confirm, message_bytes, sizeof confirm) == 0;
		if(matched) {
			// The echo leaves under the session the confirm came in on. wireguard-lwip
			// does not refer to the peer after passing a packet to ip_input, so the
			// peer may be replaced here.
			udp_sendto(udp_control, message_buffer, source_address, source_port);
			esp_worm_tunnel_set_preshared_key(s_pending_secret);
		}
		if(s_first_exchange == esp_worm_first_exchange::verified) {
			s_first_exchange = matched ? esp_worm_first_exchange::confirmed
				: esp_worm_first_exchange::mismatched;
			xSemaphoreGive(s_first_exchange_semaphore);
		}
		crypto_zero(s_pending_secret, sizeof s_pending_secret);
		s_secret_pending = false;
	}
	pbuf_free(message_buffer);
}

} // namespace

bool esp_worm_preshared_key_start(void) {
	udp_pcb* const udp_control = udp_new();
	if(udp_control == hxnil
			|| udp_bind(udp_control, IP_ADDR_ANY, ESP_WORM_PRESHARED_KEY_PORT) != ERR_OK) {
		return false;
	}
	esp_worm_tunnel_bind(*udp_control);
	s_first_exchange_semaphore = xSemaphoreCreateBinaryStatic(&s_first_exchange_storage);
	udp_recv(udp_control, s_preshared_key_receive, hxnil);
	return true;
}

bool esp_worm_preshared_key_wait_signed(void) {
	return xSemaphoreTake(s_first_exchange_semaphore,
			pdMS_TO_TICKS(ESP_WORM_PRESHARED_KEY_WAIT_MS)) == pdTRUE
		&& s_first_exchange >= esp_worm_first_exchange::verified;
}

bool esp_worm_preshared_key_wait_confirmed(void) {
	return xSemaphoreTake(s_first_exchange_semaphore,
			pdMS_TO_TICKS(ESP_WORM_PRESHARED_KEY_WAIT_MS)) == pdTRUE
		&& s_first_exchange == esp_worm_first_exchange::confirmed;
}
