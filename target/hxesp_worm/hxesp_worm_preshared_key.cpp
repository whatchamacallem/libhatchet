// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include <hx/hxptr.hpp>
#include <hx/hxrange.hpp>

#include "hxesp_worm_preshared_key.hpp"

#include "esp_random.h"

extern "C" {
#include "fips202_kyber.h"

// mlkem-native under hxesp_worm_pqc_config.h. Returns 0 unless the key fails
// the check of FIPS 203 or the heap is out.
int hxesp_worm_kem_enc_derand(uint8_t* ciphertext, uint8_t* shared_secret,
	const uint8_t* encapsulation_key, const uint8_t* coins);

// mldsa-native under hxesp_worm_pqc_config.h. Returns 0 when the signature is
// good and the heap is not out.
int hxesp_worm_dsa_verify(const uint8_t* signature, size_t signature_size, const uint8_t* message,
	size_t message_size, const uint8_t* context, size_t context_size, const uint8_t* public_key);
}

namespace {

class hxesp_worm_pbuf_delete {
public:
	void operator()(pbuf* buffer) const { pbuf_free(buffer); }
};

// The FIPS 203 size of an ML-KEM-768 ciphertext.
constexpr u16_t c_ciphertext_size = 1088u;

// The signature comes in three datagrams that each fit the tunnel's MTU.
constexpr hxsize_t c_signature_part_size = c_hxesp_worm_signature_size / 3;
static_assert(c_signature_part_size * 3 == c_hxesp_worm_signature_size);

// The signature's context and the start of a confirm's SHA3-256. Keeps both
// from other uses of their keys.
constexpr char c_context[] = "hxesp_worm";
constexpr hxsize_t c_context_size = hxsizeof<decltype(c_context)>() - 1;

// The host's ML-DSA-65 key. The file holds 22 bytes of SubjectPublicKeyInfo
// and then the key.
const uint8_t c_signing_key[] = {
#embed HXESP_WORM_SIGNING_KEY_FILE gnu::offset(22)
};
static_assert(sizeof c_signing_key == 1952u);

} // namespace

bool hxesp_worm_preshared_key::start(void) {
	udp_pcb* const udp_control = udp_new();
	if(udp_control == hxnil
			|| udp_bind(udp_control, IP_ADDR_ANY, HXESP_WORM_PRESHARED_KEY_PORT) != ERR_OK) {
		return false;
	}
	m_tunnel_.bind(*udp_control);
	m_first_exchange_semaphore_ = xSemaphoreCreateCountingStatic(2u, 0u, &m_first_exchange_storage_);
	udp_recv(udp_control, [](void* receive_context, udp_pcb* receive_control,
			pbuf* message_buffer, const ip_addr_t* source_address, u16_t source_port) {
		const hxptr<pbuf, hxesp_worm_pbuf_delete> message(message_buffer);
		static_cast<hxesp_worm_preshared_key*>(receive_context)->receive_(*receive_control,
			*message, *source_address, source_port);
	}, this);
	return true;
}

bool hxesp_worm_preshared_key::wait_confirmed(void) {
	return xSemaphoreTake(m_first_exchange_semaphore_,
			pdMS_TO_TICKS(HXESP_WORM_PRESHARED_KEY_WAIT_MS)) == pdTRUE
		&& m_first_exchange_ == hxesp_worm_first_exchange::confirmed;
}

bool hxesp_worm_preshared_key::wait_signed(void) {
	return xSemaphoreTake(m_first_exchange_semaphore_,
			pdMS_TO_TICKS(HXESP_WORM_PRESHARED_KEY_WAIT_MS)) == pdTRUE
		&& m_first_exchange_ >= hxesp_worm_first_exchange::verified;
}

void hxesp_worm_preshared_key::receive_(udp_pcb& udp_control, pbuf& message,
		const ip_addr_t& source_address, u16_t source_port) {
	// wireguard-lwip decrypts a packet into one pbuf.
	hxassertf(message.len == message.tot_len, "hxesp_worm_preshared_key: Chain");
	const uint8_t* const message_bytes = static_cast<const uint8_t*>(message.payload);

	if(message.len == c_hxesp_worm_encapsulation_key_size) {
		// A new key replaces a partly received one.
		m_signed_key_.assign(message_bytes, message_bytes + message.len);
	}
	else if(message.len == c_signature_part_size && !m_signed_key_.empty()) {
		m_signed_key_.add_range(hxmake_range(message_bytes, message_bytes + message.len));
		if(m_signed_key_.full()) {
			const bool verified = hxesp_worm_dsa_verify(
				m_signed_key_.data() + c_hxesp_worm_encapsulation_key_size,
				c_hxesp_worm_signature_size, m_signed_key_.data(),
				c_hxesp_worm_encapsulation_key_size, reinterpret_cast<const uint8_t*>(c_context),
				c_context_size, c_signing_key) == 0;
			if(m_first_exchange_ == hxesp_worm_first_exchange::waiting) {
				m_first_exchange_ = verified ? hxesp_worm_first_exchange::verified
					: hxesp_worm_first_exchange::refused;
				xSemaphoreGive(m_first_exchange_semaphore_);
			}
			hxptr<pbuf, hxesp_worm_pbuf_delete> ciphertext;
			if(verified) {
				ciphertext.reset(pbuf_alloc(PBUF_TRANSPORT, c_ciphertext_size, PBUF_RAM));
			}
			if(ciphertext) {
				hxesp_worm_secret<c_hxesp_worm_preshared_key_size> coins;
				esp_fill_random(coins.bytes.data(), static_cast<size_t>(coins.bytes.size_bytes()));
				if(hxesp_worm_kem_enc_derand(static_cast<uint8_t*>(ciphertext->payload),
						m_pending_secret_.emplace().bytes.data(), m_signed_key_.data(),
						coins.bytes.data()) == 0) {
					udp_sendto(&udp_control, ciphertext.get(), &source_address, source_port);
				}
				else {
					m_pending_secret_.reset();
				}
			}
			m_signed_key_.clear();
		}
	}
	else if(message.len == c_hxesp_worm_preshared_key_size && m_pending_secret_) {
		hxesp_worm_secret<c_context_size + c_hxesp_worm_preshared_key_size> confirm_input;
		::memcpy(confirm_input.bytes.data(), c_context, c_context_size);
		hxcopy_range(m_pending_secret_->bytes, confirm_input.bytes.data() + c_context_size);
		hxarray<uint8_t, c_hxesp_worm_preshared_key_size> confirm;
		sha3_256(confirm.data(), confirm_input.bytes.data(),
			static_cast<size_t>(confirm_input.bytes.size_bytes()));
		const bool matched = ::memcmp(confirm.data(), message_bytes,
			static_cast<size_t>(confirm.size_bytes())) == 0;
		if(matched) {
			// The echo leaves under the session the confirm came in on. wireguard-lwip
			// does not refer to the peer after passing a packet to ip_input, so the
			// peer may be replaced here.
			udp_sendto(&udp_control, &message, &source_address, source_port);
			m_tunnel_.set_preshared_key(*m_pending_secret_);
		}
		if(m_first_exchange_ == hxesp_worm_first_exchange::verified) {
			m_first_exchange_ = matched ? hxesp_worm_first_exchange::confirmed
				: hxesp_worm_first_exchange::mismatched;
			xSemaphoreGive(m_first_exchange_semaphore_);
		}
		m_pending_secret_.reset();
	}
}
