// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include "hxesp_worm_file_server.hpp"

#include "lwip/apps/tftp_common.h"

extern "C" {
#include "lwip/apps/tftp_server.h"
}

static_assert(c_hxesp_worm_store_name_length <= TFTP_MAX_FILENAME_LEN);

namespace {

// lwIP's private TFTP_MAX_PAYLOAD_SIZE.
constexpr u16_t c_block_size = 512u;

// The one transfer. Its address is lwIP's handle.
class hxesp_worm_file_transfer {
public:
	hxesp_worm_store* store = hxnull;
};

hxesp_worm_file_transfer s_file_transfer;

// lwIP's TFTP server reads the opcode and the block number from the first pbuf
// without checking its length. A shorter datagram is dropped before it does.
constexpr u16_t c_header_size = 4u;

udp_recv_fn s_tftp_receive = hxnull;

void hxesp_worm_file_server_receive(void* receive_context, udp_pcb* receive_control,
		pbuf* message, const ip_addr_t* source_address, u16_t source_port) {
	if(message->len < c_header_size) {
		pbuf_free(message);
		return;
	}
	s_tftp_receive(receive_context, receive_control, message, source_address, source_port);
}

constexpr tftp_context c_file_server_callbacks = {
	.open = [](const char* file_name, const char* transfer_mode, u8_t is_write) -> void* {
		hxesp_worm_store& store = *s_file_transfer.store;
		if(lwip_stricmp(transfer_mode, "octet") != 0
				|| !(is_write != 0u ? store.open_write(file_name) : store.open_read(file_name))) {
			return hxnil;
		}
		return &s_file_transfer;
	},
	// lwIP calls it after the last block, a timeout or an error. A write that
	// was not finished by its last block stays uncommitted.
	.close = [](void* transfer_handle) {
		static_cast<hxesp_worm_file_transfer*>(transfer_handle)->store->close(false);
	},
	.read = [](void* transfer_handle, void* block_bytes, int byte_count) {
		return static_cast<hxesp_worm_file_transfer*>(transfer_handle)->store->read(block_bytes,
			static_cast<size_t>(byte_count));
	},
	.write = [](void* transfer_handle, pbuf* block_buffer) {
		hxesp_worm_file_transfer& transfer
			= *static_cast<hxesp_worm_file_transfer*>(transfer_handle);
		// A block may be split across pbufs.
		for(const pbuf* block_part = block_buffer; block_part != hxnull;
				block_part = block_part->next) {
			if(!transfer.store->write(block_part->payload, block_part->len)) {
				return -1;
			}
		}
		// The last block is shorter than c_block_size. Its write commits the
		// upload, and a failure is an error the client gets in place of the
		// block's acknowledgement.
		if(block_buffer->tot_len < c_block_size && !transfer.store->finish()) {
			return -1;
		}
		return 0;
	},
	// lwIP calls it without a null check.
	.error = [](void*, int, const char*, int) { }
};

} // namespace

bool hxesp_worm_file_server_start(const hxesp_worm_tunnel& tunnel, hxesp_worm_store& store) {
	s_file_transfer.store = &store;
	if(tftp_init_server(&c_file_server_callbacks) != ERR_OK) {
		return false;
	}
	// lwIP keeps the server's PCB to itself, and udp_bind put it first. Nothing
	// arrives before it is bound because this runs on lwIP's thread.
	udp_pcb& server_control = *udp_pcbs;
	hxassert_hard(server_control.local_port == TFTP_PORT, "hxesp_worm_file_server_start: Port %u",
		static_cast<unsigned int>(server_control.local_port));
	s_tftp_receive = server_control.recv;
	udp_recv(&server_control, &hxesp_worm_file_server_receive, server_control.recv_arg);
	tunnel.bind(server_control);
	return true;
}
