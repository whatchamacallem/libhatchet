// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include <hx/hxarray.hpp>
#include <hx/hxfile.hpp>

#include "hxesp_worm_file_server.hpp"

#include "lwip/apps/tftp_common.h"

extern "C" {
#include "lwip/apps/tftp_server.h"
}

#include <errno.h>
#include <stdio.h>

namespace {

// lwIP's private TFTP_MAX_PAYLOAD_SIZE.
constexpr u16_t c_block_size = 512u;

class hxesp_worm_file_transfer {
public:
	// Removes a file that was not written to its end.
	void close(void) {
		m_card_file_.close();
		if(!m_finished_) {
			const int remove_status = ::remove(m_file_path_.data());
			hxassertf(remove_status == 0, "hxesp_worm_file_transfer: remove %s",
				m_file_path_.data());
			(void)remove_status;
		}
	}

	bool open(const char* file_name, const char* transfer_mode, bool is_write) {
		hxassertf(!m_card_file_.is_open(), "hxesp_worm_file_transfer: Second transfer.");

		if(lwip_stricmp(transfer_mode, "octet") != 0) {
			return false;
		}

		const int path_length = ::snprintf(m_file_path_.data(),
			static_cast<size_t>(m_file_path_.size_bytes()), HXESP_WORM_CARD_ROOT "/%s", file_name);
		hxassertf(path_length < m_file_path_.size(), "hxesp_worm_file_transfer: Name %s too long.",
			file_name);
		(void)path_length;

		const bool name_exists = m_card_file_.open(hxfile::open_mode_in, "%s",
			m_file_path_.data());
		// A read starts finished, so its close removes nothing.
		m_finished_ = !is_write;
		if(!is_write) {
			return name_exists;
		}
		if(name_exists) {
			m_card_file_.close();
			return false;
		}
		// Opening for writing truncates, and a card error does not mean the name
		// is free.
		return errno == ENOENT
			&& m_card_file_.open(hxfile::open_mode_out, "%s", m_file_path_.data());
	}

	// Returns the bytes read or -1.
	int read(void* block_bytes, size_t block_size) {
		const size_t bytes_read = m_card_file_.read(block_bytes, block_size, block_size);
		// A short read is the last block only at the end of the file.
		if(bytes_read != block_size && !m_card_file_.eof()) {
			return -1;
		}
		return static_cast<int>(bytes_read);
	}

	bool write(const pbuf& block_buffer) {
		for(const pbuf* block_part = &block_buffer; block_part != hxnull;
				block_part = block_part->next) {
			if(m_card_file_.write(block_part->payload, block_part->len) != block_part->len) {
				return false;
			}
		}
		m_finished_ = block_buffer.tot_len < c_block_size;
		return true;
	}

private:
	hxfile m_card_file_;
	// lwIP refuses a name longer than TFTP_MAX_FILENAME_LEN.
	hxarray<char, sizeof HXESP_WORM_CARD_ROOT + 1u + TFTP_MAX_FILENAME_LEN> m_file_path_;
	bool m_finished_ = true;
};

// The one transfer. Its address is lwIP's handle.
hxesp_worm_file_transfer s_file_transfer;

constexpr tftp_context c_file_server_callbacks = {
	.open = [](const char* file_name, const char* transfer_mode, u8_t is_write) -> void* {
		if(!s_file_transfer.open(file_name, transfer_mode, is_write != 0u)) {
			return hxnil;
		}
		return &s_file_transfer;
	},
	.close = [](void* transfer_handle) {
		static_cast<hxesp_worm_file_transfer*>(transfer_handle)->close();
	},
	.read = [](void* transfer_handle, void* block_bytes, int byte_count) {
		return static_cast<hxesp_worm_file_transfer*>(transfer_handle)->read(block_bytes,
			static_cast<size_t>(byte_count));
	},
	.write = [](void* transfer_handle, pbuf* block_buffer) {
		return static_cast<hxesp_worm_file_transfer*>(transfer_handle)->write(*block_buffer)
			? 0 : -1;
	},
	// lwIP calls it without a null check.
	.error = [](void*, int, const char*, int) { }
};

} // namespace

bool hxesp_worm_file_server_start(const hxesp_worm_tunnel& tunnel) {
	if(tftp_init_server(&c_file_server_callbacks) != ERR_OK) {
		return false;
	}
	// lwIP keeps the server's PCB to itself, and udp_bind put it first. Nothing
	// arrives before it is bound because this runs on lwIP's thread.
	udp_pcb& server_control = *udp_pcbs;
	hxassert_hard(server_control.local_port == TFTP_PORT, "hxesp_worm_file_server_start: Port %u",
		static_cast<unsigned int>(server_control.local_port));
	tunnel.bind(server_control);
	return true;
}
