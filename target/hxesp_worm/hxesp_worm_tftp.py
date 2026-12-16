# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# A TFTP client for hxesp_worm that asks for the options its server takes:
# blksize up to the 1388 bytes that fit the tunnel, windowsize, and tsize on a
# put. hxesp_worm_file_server.hpp describes the server. A put ends once the
# server has acknowledged its last block, which it does only after it has
# committed the file. Block numbers go on from 65535 to 0, as the server's do.
# A server that takes no option is spoken to as RFC 1350 says.
#
# usage: hxesp_worm_tftp.py [--blksize <bytes>] [--windowsize <blocks>]
#   [--tsize <bytes>] (put <address> <local file> <name> | get <address> <name> <local file>)

import argparse
import socket
import struct
import sys
import time
from typing import Dict, Final, Optional, Sequence, Tuple

# The opcodes of RFC 1350 and RFC 2347.
c_tftp_read: Final = 1
c_tftp_write: Final = 2
c_tftp_data: Final = 3
c_tftp_acknowledge: Final = 4
c_tftp_error: Final = 5
c_tftp_option_acknowledge: Final = 6
c_tftp_port: Final = 69
c_tftp_default_block_size: Final = 512

# The largest block hxesp_worm takes and its default window.
c_tftp_block_size_max: Final = 1388
c_tftp_window_size: Final = 16

# How long a request or a window waits for its answer, how long the last block
# of a put waits for the commit, and how many times each is sent.
c_tftp_wait_seconds: Final = 1.0
c_tftp_last_wait_seconds: Final = 3.0
c_tftp_send_count: Final = 6

# How long a request answered with ERROR 0 "busy" is asked again. The server
# closes a transfer whose client went away after HXESP_WORM_FILE_SERVER_IDLE_MS,
# 10 seconds.
c_tftp_busy_seconds: Final = 12.0

# The server's tick. A block the client already has, within a tick of the
# client's ACK, crossed that ACK and is not answered.
c_tftp_tick_seconds: Final = 0.1


class hxesp_worm_tftp_error(Exception):
	def __init__(self, error_code: int, error_text: str) -> None:
		super().__init__(f"ERROR {error_code} {error_text}")
		self.error_code = error_code
		self.error_text = error_text


def hxesp_worm_tftp_request(opcode: int, file_name: str, options: Dict[str, int]) -> bytes:
	request_fields = [file_name.encode("ascii"), b"octet"]
	for option_name, option_value in options.items():
		request_fields += [option_name.encode("ascii"), str(option_value).encode("ascii")]
	return struct.pack("!H", opcode) + b"\0".join(request_fields) + b"\0"


# Returns the opcode of a datagram from the server, or raises its ERROR.
def hxesp_worm_tftp_opcode(datagram: bytes) -> int:
	if len(datagram) < 4:
		return 0
	opcode, error_code = struct.unpack_from("!HH", datagram)
	if opcode == c_tftp_error:
		raise hxesp_worm_tftp_error(error_code,
			datagram[4:].split(b"\0")[0].decode("ascii", "replace"))
	return opcode


# The block size and window of an OACK, or RFC 1350's for no OACK.
def hxesp_worm_tftp_taken(datagram: bytes) -> Tuple[int, int]:
	if hxesp_worm_tftp_opcode(datagram) != c_tftp_option_acknowledge:
		return c_tftp_default_block_size, 1
	option_fields = datagram[2:].split(b"\0")[:-1]
	taken_options = {option_fields[field_index].decode("ascii").lower():
		int(option_fields[field_index + 1]) for field_index in range(0, len(option_fields) - 1, 2)}
	return taken_options.get("blksize", c_tftp_default_block_size), \
		taken_options.get("windowsize", 1)


# Sends `request` until the server answers, and asks again while it answers
# ERROR 0 "busy". Returns the answer and where it came from.
def hxesp_worm_tftp_open(transfer_socket: socket.socket, server_address: str, wait_seconds: float,
		request: bytes) -> Tuple[bytes, Tuple[str, int]]:
	busy_end = time.monotonic() + c_tftp_busy_seconds
	send_count = 0
	while send_count < c_tftp_send_count:
		transfer_socket.sendto(request, (server_address, c_tftp_port))
		transfer_socket.settimeout(wait_seconds)
		try:
			datagram, server_endpoint = transfer_socket.recvfrom(65536)
		except TimeoutError:
			send_count += 1
			continue
		if (datagram[:4] == struct.pack("!HH", c_tftp_error, 0)
				and datagram[4:].split(b"\0")[0] == b"busy" and time.monotonic() < busy_end):
			time.sleep(wait_seconds)
			continue
		return datagram, server_endpoint
	raise OSError(f"{server_address} did not answer")


def hxesp_worm_tftp_put(server_address: str, file_name: str, file_bytes: bytes,
		block_size: int = c_tftp_block_size_max, window_size: int = c_tftp_window_size,
		transfer_size: Optional[int] = None, wait_seconds: float = c_tftp_wait_seconds) -> None:
	with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as transfer_socket:
		options = {"blksize": block_size, "windowsize": window_size,
			"tsize": len(file_bytes) if transfer_size is None else transfer_size}
		datagram, server_endpoint = hxesp_worm_tftp_open(transfer_socket, server_address, wait_seconds,
			hxesp_worm_tftp_request(c_tftp_write, file_name, options))
		if hxesp_worm_tftp_opcode(datagram) == c_tftp_acknowledge and datagram[2:4] != b"\0\0":
			raise OSError(f"{file_name}: the write was not acknowledged")
		block_size, window_size = hxesp_worm_tftp_taken(datagram)
		# The last block is short, and empty when the size is a multiple of the
		# block size.
		block_count = len(file_bytes) // block_size + 1
		acknowledged_count = 0
		silence_count = 0
		while acknowledged_count < block_count:
			window_end = min(acknowledged_count + window_size, block_count)
			for block_index in range(acknowledged_count + 1, window_end + 1):
				block_start = (block_index - 1) * block_size
				transfer_socket.sendto(struct.pack("!HH", c_tftp_data, block_index & 0xffff)
					+ file_bytes[block_start:block_start + block_size], server_endpoint)
			wait_end = time.monotonic() + (c_tftp_last_wait_seconds if window_end == block_count
				else wait_seconds)
			while True:
				transfer_socket.settimeout(max(0.001, wait_end - time.monotonic()))
				try:
					datagram, sender = transfer_socket.recvfrom(65536)
				except TimeoutError:
					silence_count += 1
					if silence_count >= c_tftp_send_count:
						raise OSError(f"{file_name}: the server went silent") from None
					break
				if sender != server_endpoint \
						or hxesp_worm_tftp_opcode(datagram) != c_tftp_acknowledge:
					continue
				# Each block sent is within a window of the last acknowledged. The
				# server acknowledges the last block it has in order, after which the
				# next window starts.
				block_step = (struct.unpack_from("!H", datagram, 2)[0] - acknowledged_count) & 0xffff
				if block_step > window_end - acknowledged_count:
					continue
				acknowledged_count += block_step
				silence_count = 0
				break


def hxesp_worm_tftp_get(server_address: str, file_name: str,
		block_size: int = c_tftp_block_size_max, window_size: int = c_tftp_window_size,
		wait_seconds: float = c_tftp_wait_seconds) -> bytes:
	with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as transfer_socket:
		datagram, server_endpoint = hxesp_worm_tftp_open(transfer_socket, server_address, wait_seconds,
			hxesp_worm_tftp_request(c_tftp_read, file_name,
				{"blksize": block_size, "windowsize": window_size}))
		block_size, window_size = hxesp_worm_tftp_taken(datagram)
		file_bytes = bytearray()
		received_count = 0
		unacknowledged_count = 0
		restart_sent = False
		acknowledged_time = 0.0
		silence_count = 0
		pending_datagram: Optional[bytes] = None

		def acknowledge() -> None:
			nonlocal unacknowledged_count, acknowledged_time
			transfer_socket.sendto(struct.pack("!HH", c_tftp_acknowledge,
				received_count & 0xffff), server_endpoint)
			unacknowledged_count = 0
			acknowledged_time = time.monotonic()

		if hxesp_worm_tftp_opcode(datagram) == c_tftp_option_acknowledge:
			acknowledge()
		else:
			pending_datagram = datagram
		while True:
			if pending_datagram is not None:
				datagram, pending_datagram = pending_datagram, None
			else:
				transfer_socket.settimeout(wait_seconds)
				try:
					datagram, sender = transfer_socket.recvfrom(65536)
				except TimeoutError:
					silence_count += 1
					if silence_count >= c_tftp_send_count:
						raise OSError(f"{file_name}: the server went silent") from None
					acknowledge()
					continue
				if sender != server_endpoint:
					continue
			opcode = hxesp_worm_tftp_opcode(datagram)
			if opcode == c_tftp_option_acknowledge and received_count == 0:
				# The ACK of the OACK was lost.
				acknowledge()
				continue
			if opcode != c_tftp_data:
				continue
			silence_count = 0
			# How far past the next block in order this one is. A block already had
			# is far past it, modulo 65536.
			block_ahead = (struct.unpack_from("!H", datagram, 2)[0] - received_count - 1) & 0xffff
			if block_ahead == 0:
				file_bytes += datagram[4:]
				received_count += 1
				unacknowledged_count += 1
				restart_sent = False
				last_block = len(datagram) - 4 < block_size
				if last_block or unacknowledged_count >= window_size:
					acknowledge()
				if last_block:
					return bytes(file_bytes)
			elif block_ahead < window_size:
				# A block past a lost one: the server goes on after the last in
				# order, told once.
				if not restart_sent:
					acknowledge()
					restart_sent = True
			elif time.monotonic() - acknowledged_time >= c_tftp_tick_seconds:
				# A block already had: the server sent its window again, so the ACK
				# of it was lost. One within a tick of the ACK crossed it.
				acknowledge()


def hxesp_worm_tftp_main(command_arguments: Sequence[str]) -> int:
	argument_parser = argparse.ArgumentParser(prog="hxesp_worm_tftp.py",
		description="Puts and gets hxesp_worm's files with TFTP options.")
	argument_parser.add_argument("--blksize", type=int, default=c_tftp_block_size_max,
		metavar="<bytes>")
	argument_parser.add_argument("--windowsize", type=int, default=c_tftp_window_size,
		metavar="<blocks>")
	argument_parser.add_argument("--tsize", type=int, metavar="<bytes>",
		help="the size a put gives the server, the file's by default")
	argument_parser.add_argument("command", choices=("put", "get"))
	argument_parser.add_argument("address")
	argument_parser.add_argument("source")
	argument_parser.add_argument("destination")
	parsed_arguments = argument_parser.parse_args(command_arguments)
	start_time = time.monotonic()
	try:
		if parsed_arguments.command == "put":
			with open(parsed_arguments.source, "rb") as file_stream:
				file_bytes = file_stream.read()
			hxesp_worm_tftp_put(parsed_arguments.address, parsed_arguments.destination,
				file_bytes, parsed_arguments.blksize, parsed_arguments.windowsize,
				parsed_arguments.tsize)
		else:
			file_bytes = hxesp_worm_tftp_get(parsed_arguments.address, parsed_arguments.source,
				parsed_arguments.blksize, parsed_arguments.windowsize)
			with open(parsed_arguments.destination, "wb") as file_stream:
				file_stream.write(file_bytes)
	except hxesp_worm_tftp_error as tftp_error:
		print(f"error: {tftp_error}", file=sys.stderr)
		return 2
	except OSError as transfer_error:
		print(f"error: {transfer_error}", file=sys.stderr)
		return 1
	elapsed_seconds = max(time.monotonic() - start_time, 1e-6)
	print(f"{parsed_arguments.command} {len(file_bytes)} bytes in {elapsed_seconds:.2f} s, "
		f"{len(file_bytes) / elapsed_seconds / 1024:.0f} KiB/s")
	return 0


if __name__ == "__main__":
	sys.exit(hxesp_worm_tftp_main(sys.argv[1:]))
