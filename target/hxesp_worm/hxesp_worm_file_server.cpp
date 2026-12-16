// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include <hx/hxptr.hpp>
#include <hx/hxutility.h>

#include "hxesp_worm_file_server.hpp"

#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sys.h"
#include "lwip/tcpip.h"
#include "lwip/timeouts.h"

// lwIP's thread takes and sends the packets, the card task reads and writes
// the card, and the hash task hashes a write's bytes. They share a ring of
// bytes and a few words through atomics. lwIP's thread asks for work with a
// request word and a semaphore, and the card task answers with
// tcpip_callback_wait, so every decision about a transfer is made on lwIP's
// thread.

namespace {

// The opcodes of RFC 1350 and RFC 2347.
constexpr uint16_t c_read_request = 1u;
constexpr uint16_t c_write_request = 2u;
constexpr uint16_t c_data = 3u;
constexpr uint16_t c_acknowledge = 4u;
constexpr uint16_t c_error = 5u;
constexpr uint16_t c_option_acknowledge = 6u;

constexpr u16_t c_port = 69u;

// An opcode, and a block number or an error code.
constexpr uint16_t c_header_size = 4u;

constexpr uint16_t c_default_block_size = 512u;
// RFC 2348's least.
constexpr uint16_t c_block_size_min = 8u;
// The tunnel's MTU less the IPv4, UDP and TFTP headers. A larger datagram would
// be fragmented, and the tunnel takes no fragments.
constexpr uint16_t c_block_size_max = WIREGUARDIF_MTU - 20u - 8u - c_header_size;

constexpr uint32_t c_window_size_max = HXESP_WORM_FILE_SERVER_WINDOW_MAX;
static_assert(c_window_size_max >= 1u && c_window_size_max <= 64u);

// The card is written and read in chunks of 32 sectors, which start on a
// sector, so FatFs gives each to the card as multiple block commands.
constexpr uint32_t c_chunk_size = 16384u;
constexpr uint32_t c_ring_size = 65536u;
static_assert((c_ring_size & (c_ring_size - 1u)) == 0u && c_ring_size % c_chunk_size == 0u);
// A window and a chunk fit together, so neither side waits on the other for
// room.
static_assert(c_ring_size >= c_chunk_size + c_window_size_max * c_block_size_max);

// The longest request the server parses.
constexpr uint16_t c_request_size_max = 512u;
// The longest name, with its NUL. The store refuses any name it does not make.
constexpr size_t c_name_size = 33u;
static_assert(c_name_size > c_hxesp_worm_store_name_length);

// An OACK with "blksize", "windowsize" and "tsize" and their values.
constexpr size_t c_option_reply_size = 2u + 8u + 6u + 11u + 6u + 6u + 21u;

constexpr u32_t c_tick_ms = 100u;
constexpr uint32_t c_retries_max = 5u;

// The answer kept for an ACK rather than an ERROR.
constexpr uint16_t c_answer_acknowledge = 0xffffu;

// What lwIP's thread asks of the card task.
constexpr uint32_t c_request_open = 1u;
constexpr uint32_t c_request_finish = 2u;
constexpr uint32_t c_request_close = 4u;

constexpr UBaseType_t c_card_task_priority = tskIDLE_PRIORITY + 5u;
// FatFs, the SD driver and a commit record.
constexpr size_t c_card_stack_size = 6144u;

// Below the card task, so the hash takes the time the card task spends waiting
// on the card's transfers and never delays them.
constexpr UBaseType_t c_hash_task_priority = c_card_task_priority - 1u;
// SHA-256's schedule and lwIP's callback.
constexpr size_t c_hash_stack_size = 2048u;
// The most the hash task hashes at a time. The card task waits for one such
// step at most when it takes the hash back.
constexpr uint32_t c_hash_step_size = 4096u;

class hxesp_worm_pbuf_delete {
public:
	void operator()(pbuf* buffer) const { pbuf_free(buffer); }
};

uint16_t read_word(const uint8_t* bytes) {
	return static_cast<uint16_t>((bytes[0] << 8) | bytes[1]);
}

void write_word(uint8_t* bytes, uint16_t word) {
	bytes[0] = static_cast<uint8_t>(word >> 8);
	bytes[1] = static_cast<uint8_t>(word);
}

// Parses decimal `text` without a sign. Fails on any other character, on no
// digit and on overflow.
bool parse_decimal(const char* text, uint64_t& value) {
	if(*text == '\0') {
		return false;
	}
	value = 0u;
	for(; *text != '\0'; ++text) {
		if(*text < '0' || *text > '9'
				|| value > (UINT64_MAX - static_cast<uint64_t>(*text - '0')) / 10u) {
			return false;
		}
		value = value * 10u + static_cast<uint64_t>(*text - '0');
	}
	return true;
}

// Writes `value` as decimal digits and a NUL at `text`. Returns the size
// written.
size_t format_decimal(uint64_t value, uint8_t* text) {
	char digits[21];
	size_t digit_count = 0u;
	do {
		digits[digit_count++] = static_cast<char>('0' + value % 10u);
		value /= 10u;
	} while(value != 0u);
	for(size_t digit_index = 0u; digit_index < digit_count; ++digit_index) {
		text[digit_index] = static_cast<uint8_t>(digits[digit_count - 1u - digit_index]);
	}
	text[digit_count] = '\0';
	return digit_count + 1u;
}

// How the card task ended a transfer.
enum class hxesp_worm_card_end : uint8_t {
	committed,
	closed,
	full,
	failed
};

enum class hxesp_worm_card_event_kind : uint8_t {
	opened,
	progress,
	ended
};

// What the card task tells lwIP's thread.
class hxesp_worm_card_event {
public:
	hxesp_worm_card_event_kind kind;
	// For opened. A read that does not open is `name`.
	hxesp_worm_store_open open;
	// For ended.
	hxesp_worm_card_end end;
};

class hxesp_worm_file_server {
public:
	hxesp_worm_file_server(void) = default;

	bool start(const hxesp_worm_tunnel& tunnel, hxesp_worm_store& store);

private:
	enum class phase_t : uint8_t {
		idle,
		// The card task is opening the file.
		opening,
		writing,
		// The last block has come and the card task is committing the file.
		finishing,
		reading,
		// The card task is closing a transfer that ended early.
		closing
	};

	enum class card_state_t : uint8_t {
		idle,
		writing,
		reading
	};

	hxesp_worm_file_server(const hxesp_worm_file_server&) = delete;
	void operator=(const hxesp_worm_file_server&) = delete;

	// lwIP's thread.
	void acknowledge_(uint16_t block);
	void acknowledge_window_(void);
	void answer_(uint16_t code, const char* text);
	bool block_ready_(uint64_t block, uint16_t& size) const;
	void cancel_(void);
	void card_event_(const hxesp_worm_card_event& event);
	void card_request_(uint32_t request);
	bool card_wait_(bool (hxesp_worm_file_server::*ready)(void) const);
	void close_(void);
	void data_(const pbuf& message, uint16_t block);
	bool peer_is_(const ip_addr_t& address, u16_t port) const;
	void receive_(const pbuf& message, const ip_addr_t& address, u16_t port);
	void request_(const uint8_t* bytes, size_t size, const ip_addr_t& address, u16_t port);
	uint32_t ring_free_(uint32_t ring_in) const;
	bool ring_has_window_(void) const;
	bool ring_has_next_block_(void) const;
	void send_(const ip_addr_t& address, u16_t port, const uint8_t* bytes, size_t size);
	void send_acknowledge_(uint64_t block);
	void send_error_(const ip_addr_t& address, u16_t port, uint16_t code, const char* text);
	void send_reply_(void);
	void send_window_(void);
	void stale_data_(uint16_t block, const ip_addr_t& address, u16_t port);
	void tick_(void);
	void tick_start_(void);

	// The card task.
	void card_end_(hxesp_worm_card_end end);
	void card_work_(void);
	void hash_close_(void);
	void hash_open_(void);
	void hash_rest_(void);

	// The hash task.
	void hash_work_(void);

	// Either task.
	void card_post_(const hxesp_worm_card_event& event);

	udp_pcb* m_control_ = hxnull;
	hxesp_worm_store* m_store_ = hxnull;
	uint8_t* m_ring_ = hxnull;
	SemaphoreHandle_t m_card_semaphore_ = hxnull;
	StaticSemaphore_t m_card_semaphore_storage_ = { };
	hxarray<StackType_t, c_card_stack_size> m_card_stack_;
	StaticTask_t m_card_task_storage_ = { };
	SemaphoreHandle_t m_hash_semaphore_ = hxnull;
	StaticSemaphore_t m_hash_semaphore_storage_ = { };
	hxarray<StackType_t, c_hash_stack_size> m_hash_stack_;
	StaticTask_t m_hash_task_storage_ = { };
	// Held by the hash task for each step, and by the card task to give the
	// hash task a write's hash or to take it back.
	SemaphoreHandle_t m_hash_mutex_ = hxnull;
	StaticSemaphore_t m_hash_mutex_storage_ = { };
	// Set while the hash task hashes a write's bytes. Read and written with the
	// mutex held.
	bool m_hash_open_ = false;

	// Shared, through atomics. Each says who writes it. lwIP's thread also sets
	// them all for a new transfer, while the card task is idle and the hash task
	// has no hash.
	// c_request_* bits. Set by lwIP's thread and cleared by the card task.
	uint32_t m_card_requests_ = 0u;
	// Bytes put into the ring: by lwIP's thread on a write, by the card task on
	// a read. Counts wrap.
	uint32_t m_ring_in_ = 0u;
	// Bytes taken out of the ring: by the card task on a write, by lwIP's
	// thread on a read.
	uint32_t m_ring_out_ = 0u;
	// A write's bytes hashed: by the hash task while it has the hash, and by the
	// card task after. A byte's room is free once it is both written and hashed.
	uint32_t m_ring_hashed_ = 0u;
	// Set by the card task once a read has put the file's last byte in the ring.
	uint32_t m_ring_end_ = 0u;
	// Set by lwIP's thread when it waits for the card task to make progress, and
	// cleared by whichever side then acts.
	uint32_t m_card_waiting_ = 0u;
	// Written by lwIP's thread before it asks for an open.
	hxarray<char, c_name_size> m_card_name_;
	uint64_t m_card_size_ = c_hxesp_worm_store_size_unknown;
	bool m_card_writing_ = false;

	// The card task's own.
	card_state_t m_card_state_ = card_state_t::idle;
	// Its count of the bytes it has taken or put.
	uint32_t m_card_position_ = 0u;
	bool m_card_end_ = false;

	// lwIP's thread's own.
	phase_t m_phase_ = phase_t::idle;
	ip_addr_t m_peer_address_ = { };
	u16_t m_peer_port_ = 0u;
	bool m_writing_ = false;
	// The client sent an ERROR while the file was opening.
	bool m_cancelled_ = false;
	bool m_ticking_ = false;
	uint16_t m_block_size_ = c_default_block_size;
	uint32_t m_window_size_ = 1u;
	// The OACK, or 0 bytes for a request with no option taken.
	hxarray<uint8_t, c_option_reply_size> m_option_reply_;
	size_t m_option_reply_size_ = 0u;
	u32_t m_heard_ms_ = 0u;
	u32_t m_sent_ms_ = 0u;
	uint32_t m_retries_ = 0u;
	// A write's last block in order, and the last block acknowledged.
	uint64_t m_received_ = 0u;
	uint64_t m_acknowledged_ = 0u;
	// The window's ACK waits for room in the ring.
	bool m_acknowledge_deferred_ = false;
	// A block past a lost one has been answered since the last block in order
	// or the last tick: one restart ACK per burst, and another for the next
	// burst if that one was lost.
	bool m_restart_sent_ = false;
	// When the last ACK of a write went out.
	u32_t m_acknowledge_ms_ = 0u;
	// A read's last block acknowledged, its last block sent, and its last block
	// once the card task has read it.
	uint64_t m_acked_ = 0u;
	uint64_t m_sent_ = 0u;
	uint64_t m_final_ = 0u;
	// The OACK of a read waits for ACK 0.
	bool m_reply_outstanding_ = false;
	// The next block of a read waits for the card task.
	bool m_send_deferred_ = false;
	// A request that came while a transfer was ending.
	bool m_held_ = false;
	hxarray<uint8_t, c_request_size_max> m_held_request_;
	size_t m_held_size_ = 0u;
	ip_addr_t m_held_address_ = { };
	u16_t m_held_port_ = 0u;
	// The answer to the last block of the last write, for a client that did not
	// hear it.
	bool m_answer_kept_ = false;
	ip_addr_t m_answer_address_ = { };
	u16_t m_answer_port_ = 0u;
	uint16_t m_answer_block_ = 0u;
	// c_answer_acknowledge or an ERROR code.
	uint16_t m_answer_code_ = c_answer_acknowledge;
	const char* m_answer_text_ = "";
};

hxesp_worm_file_server s_file_server;

// -- lwIP's thread -------------------------------------------------------------

bool hxesp_worm_file_server::start(const hxesp_worm_tunnel& tunnel, hxesp_worm_store& store) {
	m_store_ = &store;
	m_ring_ = static_cast<uint8_t*>(::malloc(c_ring_size));
	m_card_semaphore_ = xSemaphoreCreateBinaryStatic(&m_card_semaphore_storage_);
	m_hash_semaphore_ = xSemaphoreCreateBinaryStatic(&m_hash_semaphore_storage_);
	m_hash_mutex_ = xSemaphoreCreateMutexStatic(&m_hash_mutex_storage_);
	if(m_ring_ == hxnull || m_card_semaphore_ == hxnull || m_hash_semaphore_ == hxnull
			|| m_hash_mutex_ == hxnull) {
		return false;
	}
	if(xTaskCreateStatic([](void* task_context) {
				hxesp_worm_file_server& server = *static_cast<hxesp_worm_file_server*>(task_context);
				for(;;) {
					xSemaphoreTake(server.m_hash_semaphore_, portMAX_DELAY);
					server.hash_work_();
				}
			}, "hash", static_cast<uint32_t>(m_hash_stack_.size_bytes()), this,
			c_hash_task_priority, m_hash_stack_.data(), &m_hash_task_storage_) == hxnull) {
		return false;
	}
	if(xTaskCreateStatic([](void* task_context) {
				hxesp_worm_file_server& server = *static_cast<hxesp_worm_file_server*>(task_context);
				for(;;) {
					xSemaphoreTake(server.m_card_semaphore_, portMAX_DELAY);
					server.card_work_();
				}
			}, "card", static_cast<uint32_t>(m_card_stack_.size_bytes()), this,
			c_card_task_priority, m_card_stack_.data(), &m_card_task_storage_) == hxnull) {
		return false;
	}
	m_control_ = udp_new();
	if(m_control_ == hxnull || udp_bind(m_control_, IP_ADDR_ANY, c_port) != ERR_OK) {
		return false;
	}
	tunnel.bind(*m_control_);
	udp_recv(m_control_, [](void* receive_context, udp_pcb*, pbuf* message_buffer,
			const ip_addr_t* source_address, u16_t source_port) {
		const hxptr<pbuf, hxesp_worm_pbuf_delete> message(message_buffer);
		static_cast<hxesp_worm_file_server*>(receive_context)->receive_(*message, *source_address,
			source_port);
	}, this);
	return true;
}

bool hxesp_worm_file_server::peer_is_(const ip_addr_t& address, u16_t port) const {
	return m_phase_ != phase_t::idle && port == m_peer_port_
		&& ip_addr_eq(&address, &m_peer_address_);
}

void hxesp_worm_file_server::receive_(const pbuf& message, const ip_addr_t& address, u16_t port) {
	uint8_t header[c_header_size];
	if(message.tot_len < c_header_size
			|| pbuf_copy_partial(&message, header, c_header_size, 0u) != c_header_size) {
		return;
	}
	const uint16_t opcode = read_word(header);
	const uint16_t word = read_word(header + 2);
	const bool current = peer_is_(address, port);
	switch(opcode) {
	case c_read_request:
	case c_write_request: {
		if(message.tot_len > c_request_size_max) {
			send_error_(address, port, 4u, "illegal operation");
			break;
		}
		hxarray<uint8_t, c_request_size_max> request;
		const size_t request_size = pbuf_copy_partial(&message, request.data(), message.tot_len,
			0u);
		request_(request.data(), request_size, address, port);
		break;
	}
	case c_data:
		if(!current) {
			stale_data_(word, address, port);
		}
		else if(m_phase_ == phase_t::writing) {
			m_heard_ms_ = sys_now();
			data_(message, word);
		}
		break;
	case c_acknowledge:
		if(!current) {
			send_error_(address, port, 5u, "unknown transfer ID");
		}
		else if(m_phase_ == phase_t::reading) {
			m_heard_ms_ = sys_now();
			acknowledge_(word);
		}
		break;
	case c_error:
		if(current) {
			cancel_();
		}
		break;
	default:
		send_error_(address, port, 4u, "illegal operation");
		break;
	}
}

// The opcode, the name and mode, and the options, each a string with a NUL.
void hxesp_worm_file_server::request_(const uint8_t* bytes, size_t size,
		const ip_addr_t& address, u16_t port) {
	const uint16_t opcode = read_word(bytes);
	if(m_phase_ != phase_t::idle) {
		if(peer_is_(address, port)) {
			// A repeated request, whose reply was lost, gets it again. Anything
			// later has already answered it.
			if(opcode == c_write_request && m_phase_ == phase_t::writing && m_received_ == 0u) {
				m_heard_ms_ = sys_now();
				send_reply_();
			}
			else if(opcode == c_read_request && m_phase_ == phase_t::reading
					&& m_reply_outstanding_) {
				m_heard_ms_ = sys_now();
				send_reply_();
			}
			return;
		}
		// A transfer that is ending takes the card task for a moment more. One
		// request is held until then, and a repeat of it is dropped.
		if(m_phase_ == phase_t::finishing || m_phase_ == phase_t::closing) {
			if(!m_held_) {
				m_held_ = true;
				::memcpy(m_held_request_.data(), bytes, size);
				m_held_size_ = size;
				ip_addr_copy(m_held_address_, address);
				m_held_port_ = port;
				return;
			}
			if(port == m_held_port_ && ip_addr_eq(&address, &m_held_address_)) {
				return;
			}
		}
		send_error_(address, port, 0u, "busy");
		return;
	}

	char request[c_request_size_max + 1u];
	::memcpy(request, bytes, size);
	request[size] = '\0';
	const char* const request_end = request + size;
	const char* const name = request + 2;
	const size_t name_length = ::strlen(name);
	const char* const mode = name + name_length + 1;
	if(name_length == 0u || name_length >= c_name_size || mode >= request_end
			|| lwip_stricmp(mode, "octet") != 0) {
		send_error_(address, port, 4u, "illegal operation");
		return;
	}

	// RFC 2347. An option that does not parse, or that the server does not
	// take, is left out of the OACK.
	const bool writing = opcode == c_write_request;
	uint16_t block_size = c_default_block_size;
	uint32_t window_size = 1u;
	uint64_t transfer_size = c_hxesp_worm_store_size_unknown;
	bool block_size_taken = false;
	bool window_size_taken = false;
	bool size_taken = false;
	const char* option = mode + ::strlen(mode) + 1;
	while(option < request_end) {
		const char* const value_text = option + ::strlen(option) + 1;
		if(value_text >= request_end) {
			break;
		}
		uint64_t value = 0u;
		if(parse_decimal(value_text, value)) {
			if(lwip_stricmp(option, "blksize") == 0 && value >= c_block_size_min) {
				block_size = value < c_block_size_max ? static_cast<uint16_t>(value)
					: c_block_size_max;
				block_size_taken = true;
			}
			else if(lwip_stricmp(option, "windowsize") == 0 && value >= 1u) {
				window_size = value < c_window_size_max ? static_cast<uint32_t>(value)
					: c_window_size_max;
				window_size_taken = true;
			}
			else if(lwip_stricmp(option, "tsize") == 0 && writing
					&& value != c_hxesp_worm_store_size_unknown) {
				transfer_size = value;
				size_taken = true;
			}
		}
		option = value_text + ::strlen(value_text) + 1;
	}

	m_option_reply_size_ = 0u;
	if(block_size_taken || window_size_taken || size_taken) {
		uint8_t* const reply = m_option_reply_.data();
		write_word(reply, c_option_acknowledge);
		size_t reply_size = 2u;
		auto add = [&](const char* option_name, uint64_t value) {
			const size_t option_name_size = ::strlen(option_name) + 1u;
			::memcpy(reply + reply_size, option_name, option_name_size);
			reply_size += option_name_size;
			reply_size += format_decimal(value, reply + reply_size);
		};
		if(block_size_taken) {
			add("blksize", block_size);
		}
		if(window_size_taken) {
			add("windowsize", window_size);
		}
		if(size_taken) {
			add("tsize", transfer_size);
		}
		hxassertf(reply_size <= c_option_reply_size, "hxesp_worm_file_server OACK %u",
			static_cast<unsigned int>(reply_size));
		m_option_reply_size_ = reply_size;
	}

	m_phase_ = phase_t::opening;
	ip_addr_copy(m_peer_address_, address);
	m_peer_port_ = port;
	m_writing_ = writing;
	m_cancelled_ = false;
	m_block_size_ = block_size;
	m_window_size_ = window_size;
	m_heard_ms_ = sys_now();
	m_sent_ms_ = m_heard_ms_;
	m_retries_ = 0u;
	m_received_ = 0u;
	m_acknowledged_ = 0u;
	m_acknowledge_deferred_ = false;
	m_restart_sent_ = false;
	m_acked_ = 0u;
	m_sent_ = 0u;
	m_final_ = 0u;
	m_reply_outstanding_ = false;
	m_send_deferred_ = false;
	if(writing && m_answer_kept_) {
		// A new write ends what the last one's client may still ask.
		m_answer_kept_ = false;
	}

	// The card task is idle, so it reads none of these until it is asked. The
	// hash task has no hash until the card task gives it one.
	::memcpy(m_card_name_.data(), name, name_length + 1u);
	m_card_size_ = transfer_size;
	m_card_writing_ = writing;
	__atomic_store_n(&m_ring_in_, 0u, __ATOMIC_RELAXED);
	__atomic_store_n(&m_ring_out_, 0u, __ATOMIC_RELAXED);
	__atomic_store_n(&m_ring_hashed_, 0u, __ATOMIC_RELAXED);
	__atomic_store_n(&m_ring_end_, 0u, __ATOMIC_RELAXED);
	__atomic_store_n(&m_card_waiting_, 0u, __ATOMIC_RELAXED);
	// Replaces any request the card task found too late to act on.
	__atomic_store_n(&m_card_requests_, c_request_open, __ATOMIC_RELEASE);
	xSemaphoreGive(m_card_semaphore_);
	tick_start_();
}

void hxesp_worm_file_server::card_request_(uint32_t request) {
	__atomic_fetch_or(&m_card_requests_, request, __ATOMIC_RELEASE);
	xSemaphoreGive(m_card_semaphore_);
}

void hxesp_worm_file_server::close_(void) {
	m_phase_ = phase_t::closing;
	card_request_(c_request_close);
}

void hxesp_worm_file_server::cancel_(void) {
	switch(m_phase_) {
	case phase_t::opening:
		m_cancelled_ = true;
		break;
	case phase_t::writing:
	case phase_t::reading:
		close_();
		break;
	default:
		// A commit that has begun is finished, and a close is already asked for.
		break;
	}
}

// Has `ready` be true, now or when the card task next makes progress. Returns
// true when it is true now, and false when the card task's event will come.
bool hxesp_worm_file_server::card_wait_(bool (hxesp_worm_file_server::*ready)(void) const) {
	if((this->*ready)()) {
		return true;
	}
	__atomic_store_n(&m_card_waiting_, 1u, __ATOMIC_SEQ_CST);
	// The card task may have made progress before it could see the flag.
	return (this->*ready)() && __atomic_exchange_n(&m_card_waiting_, 0u, __ATOMIC_SEQ_CST) != 0u;
}

// The room a write has in the ring. A byte's room is free once the card task
// has written it and the hash task, or the card task in its place, has hashed
// it, in either order.
uint32_t hxesp_worm_file_server::ring_free_(uint32_t ring_in) const {
	const uint32_t unwritten = ring_in - __atomic_load_n(&m_ring_out_, __ATOMIC_ACQUIRE);
	const uint32_t unhashed = ring_in - __atomic_load_n(&m_ring_hashed_, __ATOMIC_ACQUIRE);
	return c_ring_size - hxmax(unwritten, unhashed);
}

bool hxesp_worm_file_server::ring_has_window_(void) const {
	return ring_free_(__atomic_load_n(&m_ring_in_, __ATOMIC_RELAXED))
		>= m_window_size_ * m_block_size_;
}

// Acknowledges the blocks received so far, now if the ring has room for the
// next window and otherwise once the card task has made it.
void hxesp_worm_file_server::acknowledge_window_(void) {
	m_acknowledge_deferred_ = true;
	if(card_wait_(&hxesp_worm_file_server::ring_has_window_)) {
		m_acknowledge_deferred_ = false;
		m_acknowledged_ = m_received_;
		send_acknowledge_(m_received_);
	}
}

void hxesp_worm_file_server::data_(const pbuf& message, uint16_t block) {
	const uint16_t ahead = static_cast<uint16_t>(block - static_cast<uint16_t>(m_received_ + 1u));
	if(ahead != 0u) {
		if(m_acknowledge_deferred_) {
			return;
		}
		if(ahead < m_window_size_) {
			// A block past a lost one. The client goes on from the last block in
			// order once it hears it, so it is said once.
			if(!m_restart_sent_) {
				m_restart_sent_ = true;
				acknowledge_window_();
			}
		}
		else if(sys_now() - m_acknowledge_ms_ >= c_tick_ms) {
			// A block the server has: the client did not hear the ACK and sent
			// its window again. One that comes within a tick of an ACK crossed
			// it, and its client hears it: a second copy would make the client
			// send its next window twice, whose copy would bring a third.
			acknowledge_window_();
		}
		return;
	}
	const uint32_t size = message.tot_len - c_header_size;
	if(size > m_block_size_) {
		send_error_(m_peer_address_, m_peer_port_, 4u, "illegal operation");
		close_();
		return;
	}
	const uint32_t ring_in = __atomic_load_n(&m_ring_in_, __ATOMIC_RELAXED);
	if(ring_free_(ring_in) < size) {
		// Only a client that sends past its window gets here. It sends the
		// block again.
		return;
	}
	const uint32_t position = ring_in & (c_ring_size - 1u);
	const uint32_t first_size = hxmin(size, c_ring_size - position);
	pbuf_copy_partial(&message, m_ring_ + position, static_cast<u16_t>(first_size), c_header_size);
	if(first_size < size) {
		pbuf_copy_partial(&message, m_ring_, static_cast<u16_t>(size - first_size),
			static_cast<u16_t>(c_header_size + first_size));
	}
	__atomic_store_n(&m_ring_in_, ring_in + size, __ATOMIC_RELEASE);
	++m_received_;
	m_restart_sent_ = false;
	xSemaphoreGive(m_hash_semaphore_);

	if(size < m_block_size_) {
		// The last block. Its ACK waits for the commit.
		m_phase_ = phase_t::finishing;
		card_request_(c_request_finish);
		return;
	}
	if(ring_in + size - __atomic_load_n(&m_ring_out_, __ATOMIC_RELAXED) >= c_chunk_size) {
		xSemaphoreGive(m_card_semaphore_);
	}
	if(m_received_ - m_acknowledged_ >= m_window_size_) {
		acknowledge_window_();
	}
}

// DATA from a client with no transfer: the last write's, which did not hear
// its answer, or a stranger's.
void hxesp_worm_file_server::stale_data_(uint16_t block, const ip_addr_t& address, u16_t port) {
	if(m_answer_kept_ && port == m_answer_port_ && ip_addr_eq(&address, &m_answer_address_)) {
		if(m_answer_code_ != c_answer_acknowledge) {
			send_error_(address, port, m_answer_code_, m_answer_text_);
		}
		else if(block == m_answer_block_) {
			uint8_t acknowledgement[c_header_size];
			write_word(acknowledgement, c_acknowledge);
			write_word(acknowledgement + 2, block);
			send_(address, port, acknowledgement, sizeof acknowledgement);
		}
		return;
	}
	send_error_(address, port, 5u, "unknown transfer ID");
}

// Ends a write with its last answer, and keeps the answer for its client.
void hxesp_worm_file_server::answer_(uint16_t code, const char* text) {
	m_answer_kept_ = true;
	ip_addr_copy(m_answer_address_, m_peer_address_);
	m_answer_port_ = m_peer_port_;
	m_answer_block_ = static_cast<uint16_t>(m_received_);
	m_answer_code_ = code;
	m_answer_text_ = text;
	if(code == c_answer_acknowledge) {
		send_acknowledge_(m_received_);
	}
	else {
		send_error_(m_peer_address_, m_peer_port_, code, text);
	}
}

// Sets `size` and returns true when the bytes of `block` of a read are in the
// ring.
bool hxesp_worm_file_server::block_ready_(uint64_t block, uint16_t& size) const {
	const bool end = __atomic_load_n(&m_ring_end_, __ATOMIC_ACQUIRE) != 0u;
	const uint32_t ring_out = __atomic_load_n(&m_ring_out_, __ATOMIC_RELAXED);
	const uint32_t available = __atomic_load_n(&m_ring_in_, __ATOMIC_ACQUIRE) - ring_out;
	// Within a window of the last block acknowledged, which is in the ring.
	const uint32_t start = static_cast<uint32_t>(block - 1u - m_acked_) * m_block_size_;
	if(available >= start + m_block_size_) {
		size = m_block_size_;
		return true;
	}
	if(end && available >= start) {
		size = static_cast<uint16_t>(available - start);
		return true;
	}
	return false;
}

bool hxesp_worm_file_server::ring_has_next_block_(void) const {
	uint16_t size = 0u;
	return block_ready_(m_sent_ + 1u, size);
}

// Sends the blocks of the window after the last one sent, as far as the card
// task has read.
void hxesp_worm_file_server::send_window_(void) {
	m_send_deferred_ = false;
	const uint32_t ring_out = __atomic_load_n(&m_ring_out_, __ATOMIC_RELAXED);
	while(m_sent_ < m_acked_ + m_window_size_ && (m_final_ == 0u || m_sent_ < m_final_)) {
		uint16_t size = 0u;
		if(!block_ready_(m_sent_ + 1u, size)) {
			m_send_deferred_ = true;
			if(card_wait_(&hxesp_worm_file_server::ring_has_next_block_)) {
				continue;
			}
			return;
		}
		const uint64_t block = m_sent_ + 1u;
		const hxptr<pbuf, hxesp_worm_pbuf_delete> packet(pbuf_alloc(PBUF_TRANSPORT,
			static_cast<u16_t>(c_header_size + size), PBUF_RAM));
		if(!packet) {
			// Lost like a dropped datagram. The window is sent again.
			return;
		}
		uint8_t* const bytes = static_cast<uint8_t*>(packet->payload);
		write_word(bytes, c_data);
		write_word(bytes + 2, static_cast<uint16_t>(block));
		const uint32_t position = (ring_out + static_cast<uint32_t>(block - 1u - m_acked_)
			* m_block_size_) & (c_ring_size - 1u);
		const uint32_t first_size = hxmin<uint32_t>(size, c_ring_size - position);
		::memcpy(bytes + c_header_size, m_ring_ + position, first_size);
		::memcpy(bytes + c_header_size + first_size, m_ring_, size - first_size);
		udp_sendto(m_control_, packet.get(), &m_peer_address_, m_peer_port_);
		m_sent_ = block;
		m_sent_ms_ = sys_now();
		if(size < m_block_size_) {
			m_final_ = block;
		}
	}
}

void hxesp_worm_file_server::acknowledge_(uint16_t block) {
	if(m_reply_outstanding_) {
		if(block == 0u) {
			m_reply_outstanding_ = false;
			m_retries_ = 0u;
			send_window_();
		}
		return;
	}
	// Each block sent is within a window of the last one acknowledged.
	const uint16_t step = static_cast<uint16_t>(block - static_cast<uint16_t>(m_acked_));
	if(step == 0u || step > m_sent_ - m_acked_) {
		// A repeat or a stray. A lost window is sent again on time.
		return;
	}
	m_acked_ += step;
	m_retries_ = 0u;
	__atomic_store_n(&m_ring_out_, static_cast<uint32_t>(m_acked_ * m_block_size_),
		__ATOMIC_RELEASE);
	if(m_acked_ == m_final_) {
		close_();
		return;
	}
	xSemaphoreGive(m_card_semaphore_);
	// RFC 7440: the next window starts after the block acknowledged, whether it
	// ended the window or came before a lost one.
	m_sent_ = m_acked_;
	send_window_();
}

void hxesp_worm_file_server::card_event_(const hxesp_worm_card_event& event) {
	switch(event.kind) {
	case hxesp_worm_card_event_kind::opened:
		hxassertf(m_phase_ == phase_t::opening, "hxesp_worm_file_server opened %d",
			static_cast<int>(m_phase_));
		if(event.open != hxesp_worm_store_open::opened) {
			m_phase_ = phase_t::idle;
			if(m_cancelled_) {
				return;
			}
			if(!m_writing_) {
				send_error_(m_peer_address_, m_peer_port_, 1u, "file not found");
				return;
			}
			switch(event.open) {
			case hxesp_worm_store_open::busy:
				send_error_(m_peer_address_, m_peer_port_, 0u, "busy");
				break;
			case hxesp_worm_store_open::exists:
				send_error_(m_peer_address_, m_peer_port_, 6u, "file exists");
				break;
			case hxesp_worm_store_open::full:
				send_error_(m_peer_address_, m_peer_port_, 3u, "disk full");
				break;
			default:
				send_error_(m_peer_address_, m_peer_port_, 2u, "access violation");
				break;
			}
			return;
		}
		if(m_cancelled_) {
			close_();
			return;
		}
		m_phase_ = m_writing_ ? phase_t::writing : phase_t::reading;
		m_heard_ms_ = sys_now();
		if(m_writing_ || m_option_reply_size_ != 0u) {
			m_reply_outstanding_ = !m_writing_;
			send_reply_();
		}
		else {
			send_window_();
		}
		return;
	case hxesp_worm_card_event_kind::progress:
		if(m_phase_ == phase_t::writing && m_acknowledge_deferred_) {
			acknowledge_window_();
		}
		else if(m_phase_ == phase_t::reading && m_send_deferred_) {
			send_window_();
		}
		return;
	case hxesp_worm_card_event_kind::ended:
		break;
	}

	switch(m_phase_) {
	case phase_t::writing:
	case phase_t::finishing:
		if(event.end == hxesp_worm_card_end::committed) {
			answer_(c_answer_acknowledge, "");
		}
		else if(event.end == hxesp_worm_card_end::full) {
			answer_(3u, "disk full");
		}
		else {
			answer_(0u, "write failed");
		}
		break;
	case phase_t::reading:
		send_error_(m_peer_address_, m_peer_port_, 0u, "read failed");
		break;
	default:
		// A transfer ended early is closed with no answer.
		break;
	}
	m_phase_ = phase_t::idle;
	if(m_held_) {
		m_held_ = false;
		const ip_addr_t held_address = m_held_address_;
		request_(m_held_request_.data(), m_held_size_, held_address, m_held_port_);
	}
}

// Every 100 ms while a transfer is open.
void hxesp_worm_file_server::tick_(void) {
	const u32_t now = sys_now();
	m_restart_sent_ = false;
	if(m_phase_ == phase_t::writing || m_phase_ == phase_t::reading) {
		if(now - m_heard_ms_ >= HXESP_WORM_FILE_SERVER_IDLE_MS) {
			// A write closed this way stays on the card uncommitted.
			close_();
		}
		else if(m_phase_ == phase_t::reading && (m_reply_outstanding_ || m_sent_ > m_acked_)
				&& now - m_sent_ms_ >= HXESP_WORM_FILE_SERVER_RETRY_MS) {
			if(++m_retries_ > c_retries_max) {
				close_();
			}
			else if(m_reply_outstanding_) {
				send_reply_();
			}
			else {
				m_sent_ = m_acked_;
				send_window_();
			}
		}
	}
	m_ticking_ = m_phase_ != phase_t::idle;
	if(m_ticking_) {
		sys_timeout(c_tick_ms, [](void*) { s_file_server.tick_(); }, hxnull);
	}
}

void hxesp_worm_file_server::tick_start_(void) {
	if(!m_ticking_) {
		m_ticking_ = true;
		sys_timeout(c_tick_ms, [](void*) { s_file_server.tick_(); }, hxnull);
	}
}

// The OACK when options were taken, and otherwise ACK 0 of a write.
void hxesp_worm_file_server::send_reply_(void) {
	m_sent_ms_ = sys_now();
	if(m_option_reply_size_ != 0u) {
		send_(m_peer_address_, m_peer_port_, m_option_reply_.data(), m_option_reply_size_);
	}
	else {
		send_acknowledge_(0u);
	}
}

void hxesp_worm_file_server::send_acknowledge_(uint64_t block) {
	m_acknowledge_ms_ = sys_now();
	uint8_t acknowledgement[c_header_size];
	write_word(acknowledgement, c_acknowledge);
	write_word(acknowledgement + 2, static_cast<uint16_t>(block));
	send_(m_peer_address_, m_peer_port_, acknowledgement, sizeof acknowledgement);
}

void hxesp_worm_file_server::send_error_(const ip_addr_t& address, u16_t port, uint16_t code,
		const char* text) {
	uint8_t error[c_header_size + 32u];
	const size_t text_size = ::strlen(text) + 1u;
	hxassertf(text_size <= sizeof error - c_header_size, "hxesp_worm_file_server %s", text);
	write_word(error, c_error);
	write_word(error + 2, code);
	::memcpy(error + c_header_size, text, text_size);
	send_(address, port, error, c_header_size + text_size);
}

void hxesp_worm_file_server::send_(const ip_addr_t& address, u16_t port, const uint8_t* bytes,
		size_t size) {
	const hxptr<pbuf, hxesp_worm_pbuf_delete> packet(pbuf_alloc(PBUF_TRANSPORT,
		static_cast<u16_t>(size), PBUF_RAM));
	// A packet that cannot be made is lost like any other.
	if(packet) {
		::memcpy(packet->payload, bytes, size);
		udp_sendto(m_control_, packet.get(), &address, port);
	}
}

// -- The card task -------------------------------------------------------------

// Also posts the hash task's progress.
void hxesp_worm_file_server::card_post_(const hxesp_worm_card_event& event) {
	auto call = [](void* event_context) {
		s_file_server.card_event_(*static_cast<const hxesp_worm_card_event*>(event_context));
	};
	// Fails only when lwIP has no memory for the message, which is retried.
	while(tcpip_callback_wait(call, const_cast<hxesp_worm_card_event*>(&event)) != ERR_OK) {
		vTaskDelay(1u);
	}
}

void hxesp_worm_file_server::card_end_(hxesp_worm_card_end end) {
	m_card_state_ = card_state_t::idle;
	hxesp_worm_card_event event = { };
	event.kind = hxesp_worm_card_event_kind::ended;
	event.end = end;
	card_post_(event);
}

// Gives the hash task the open write's hash, before lwIP's thread hears of the
// open and so before any byte of it comes.
void hxesp_worm_file_server::hash_open_(void) {
	xSemaphoreTake(m_hash_mutex_, portMAX_DELAY);
	m_hash_open_ = true;
	xSemaphoreGive(m_hash_mutex_);
}

// Takes the hash back. A step the hash task has begun ends first, raised to
// the card task's priority while the card task waits for the mutex. The hash
// task then hashes nothing until the next write.
void hxesp_worm_file_server::hash_close_(void) {
	xSemaphoreTake(m_hash_mutex_, portMAX_DELAY);
	m_hash_open_ = false;
	xSemaphoreGive(m_hash_mutex_);
}

// Hashes what the hash task did not, after hash_close_ and once every byte of
// the write is written.
void hxesp_worm_file_server::hash_rest_(void) {
	uint32_t hashed = __atomic_load_n(&m_ring_hashed_, __ATOMIC_RELAXED);
	while(hashed != m_card_position_) {
		const uint32_t position = hashed & (c_ring_size - 1u);
		const uint32_t size = hxmin(m_card_position_ - hashed, c_ring_size - position);
		m_store_->hash(m_ring_ + position, size);
		hashed += size;
	}
	__atomic_store_n(&m_ring_hashed_, hashed, __ATOMIC_RELEASE);
}

// Does what is asked of it and what the ring allows, until neither has more.
void hxesp_worm_file_server::card_work_(void) {
	for(;;) {
		uint32_t requests = __atomic_load_n(&m_card_requests_, __ATOMIC_ACQUIRE);
		hxesp_worm_card_event event = { };
		switch(m_card_state_) {
		case card_state_t::idle:
			if((requests & c_request_open) != 0u) {
				__atomic_fetch_and(&m_card_requests_, ~c_request_open, __ATOMIC_RELAXED);
				event.kind = hxesp_worm_card_event_kind::opened;
				m_card_position_ = 0u;
				m_card_end_ = false;
				if(m_card_writing_) {
					event.open = m_store_->open_write(m_card_name_.data(), m_card_size_);
					if(event.open == hxesp_worm_store_open::opened) {
						m_card_state_ = card_state_t::writing;
						hash_open_();
					}
				}
				else if(m_store_->open_read(m_card_name_.data())) {
					event.open = hxesp_worm_store_open::opened;
					m_card_state_ = card_state_t::reading;
				}
				else {
					event.open = hxesp_worm_store_open::name;
				}
				card_post_(event);
				continue;
			}
			// A finish or close that came after its transfer ended. An open asked
			// for meanwhile stays.
			if(requests == 0u || __atomic_compare_exchange_n(&m_card_requests_, &requests, 0u,
					false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
				return;
			}
			continue;

		case card_state_t::writing: {
			if((requests & c_request_close) != 0u) {
				__atomic_fetch_and(&m_card_requests_, ~c_request_close, __ATOMIC_RELAXED);
				hash_close_();
				m_store_->close();
				card_end_(hxesp_worm_card_end::closed);
				continue;
			}
			const uint32_t available = __atomic_load_n(&m_ring_in_, __ATOMIC_ACQUIRE)
				- m_card_position_;
			const bool finish = (requests & c_request_finish) != 0u;
			if(available < c_chunk_size && !finish) {
				return;
			}
			// A chunk, or the rest at the finish. Each starts on a chunk.
			const uint32_t size = hxmin(available, c_chunk_size);
			if(size != 0u) {
				const hxesp_worm_store_write written = m_store_->write(
					m_ring_ + (m_card_position_ & (c_ring_size - 1u)), size);
				if(written != hxesp_worm_store_write::written) {
					hash_close_();
					m_store_->close();
					card_end_(written == hxesp_worm_store_write::full ? hxesp_worm_card_end::full
						: hxesp_worm_card_end::failed);
					continue;
				}
				m_card_position_ += size;
				__atomic_store_n(&m_ring_out_, m_card_position_, __ATOMIC_RELEASE);
				if(__atomic_exchange_n(&m_card_waiting_, 0u, __ATOMIC_SEQ_CST) != 0u) {
					event.kind = hxesp_worm_card_event_kind::progress;
					card_post_(event);
				}
				continue;
			}
			__atomic_fetch_and(&m_card_requests_, ~c_request_finish, __ATOMIC_RELAXED);
			hash_close_();
			hash_rest_();
			card_end_(m_store_->finish() ? hxesp_worm_card_end::committed
				: hxesp_worm_card_end::failed);
			continue;
		}

		case card_state_t::reading: {
			if((requests & c_request_close) != 0u) {
				__atomic_fetch_and(&m_card_requests_, ~c_request_close, __ATOMIC_RELAXED);
				m_store_->close();
				card_end_(hxesp_worm_card_end::closed);
				continue;
			}
			if(m_card_end_ || c_ring_size - (m_card_position_
					- __atomic_load_n(&m_ring_out_, __ATOMIC_ACQUIRE)) < c_chunk_size) {
				return;
			}
			const int size = m_store_->read(m_ring_ + (m_card_position_ & (c_ring_size - 1u)),
				c_chunk_size);
			if(size < 0) {
				m_store_->close();
				card_end_(hxesp_worm_card_end::failed);
				continue;
			}
			m_card_position_ += static_cast<uint32_t>(size);
			__atomic_store_n(&m_ring_in_, m_card_position_, __ATOMIC_RELEASE);
			if(static_cast<uint32_t>(size) < c_chunk_size) {
				m_card_end_ = true;
				__atomic_store_n(&m_ring_end_, 1u, __ATOMIC_RELEASE);
			}
			if(__atomic_exchange_n(&m_card_waiting_, 0u, __ATOMIC_SEQ_CST) != 0u) {
				event.kind = hxesp_worm_card_event_kind::progress;
				card_post_(event);
			}
			continue;
		}
		}
	}
}

// -- The hash task -------------------------------------------------------------

// Hashes a write's bytes as lwIP's thread puts them in the ring, ahead of the
// card task's writes or behind them, until it has caught up or has no hash.
void hxesp_worm_file_server::hash_work_(void) {
	for(;;) {
		xSemaphoreTake(m_hash_mutex_, portMAX_DELAY);
		uint32_t size = 0u;
		if(m_hash_open_) {
			const uint32_t hashed = __atomic_load_n(&m_ring_hashed_, __ATOMIC_RELAXED);
			const uint32_t position = hashed & (c_ring_size - 1u);
			size = hxmin(hxmin(__atomic_load_n(&m_ring_in_, __ATOMIC_ACQUIRE) - hashed,
				c_ring_size - position), c_hash_step_size);
			if(size != 0u) {
				m_store_->hash(m_ring_ + position, size);
				__atomic_store_n(&m_ring_hashed_, hashed + size, __ATOMIC_RELEASE);
			}
		}
		xSemaphoreGive(m_hash_mutex_);
		if(size == 0u) {
			return;
		}
		// lwIP's thread may wait for this room rather than the card task's.
		if(__atomic_exchange_n(&m_card_waiting_, 0u, __ATOMIC_SEQ_CST) != 0u) {
			hxesp_worm_card_event event = { };
			event.kind = hxesp_worm_card_event_kind::progress;
			card_post_(event);
		}
	}
}

} // namespace

bool hxesp_worm_file_server_start(const hxesp_worm_tunnel& tunnel, hxesp_worm_store& store) {
	return s_file_server.start(tunnel, store);
}
