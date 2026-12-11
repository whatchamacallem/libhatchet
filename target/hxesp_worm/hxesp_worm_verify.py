# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# Checks the files of hxesp_worm against its commit records, from a copy of the
# TF card or over TFTP. hxesp_worm_store.hpp describes the records.
#
# Every record must be there from +00000001 on, with no gap, and rebuild to the
# same line and chain. Every file a record names must have its size and
# SHA-256. A chain given with --chain must be the chain of one of the records,
# which shows that no record up to it changed since it was taken. The last line
# printed is the chain to give next time.
#
# A copy of the card also shows the files no record names, which are the
# partial files of transfers that did not finish. TFTP cannot list them.
#
# usage: hxesp_worm_verify.py [--chain <hex>]... (<card directory> | --tftp <address>)

import argparse
import hashlib
import os
import re
import socket
import struct
import sys
from typing import Callable, Dict, Final, List, Optional, Sequence

c_record_pattern: Final = re.compile(
	r"hxesp_worm 1 (0|[1-9][0-9]{0,9}) ([A-Za-z0-9][A-Za-z0-9._-]{0,19}) (0|[1-9][0-9]{0,19}) "
	r"([0-9a-f]{64}) ([0-9a-f]{64})\n")
c_record_index_max: Final = 99999999

# TFTP's opcodes, RFC 1350.
c_tftp_read: Final = 1
c_tftp_data: Final = 3
c_tftp_acknowledge: Final = 4
c_tftp_error: Final = 5
c_tftp_block_size: Final = 512
c_tftp_port: Final = 69


def hxesp_worm_record_name(record_index: int) -> str:
	return f"+{record_index:08d}"


class hxesp_worm_missing(Exception):
	pass


def hxesp_worm_directory_reader(card_directory: str) -> Callable[[str], bytes]:
	def read_file(file_name: str) -> bytes:
		try:
			with open(os.path.join(card_directory, file_name), "rb") as file_stream:
				return file_stream.read()
		except FileNotFoundError as missing_error:
			raise hxesp_worm_missing(file_name) from missing_error
	return read_file


def hxesp_worm_tftp_reader(server_address: str, timeout_seconds: float) -> Callable[[str], bytes]:
	# An octet mode read request. A short block ends the file.
	def read_file(file_name: str) -> bytes:
		with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as transfer_socket:
			transfer_socket.settimeout(timeout_seconds)
			request = struct.pack("!H", c_tftp_read) + file_name.encode("ascii") + b"\0octet\0"
			transfer_socket.sendto(request, (server_address, c_tftp_port))
			file_bytes = bytearray()
			expected_block = 1
			server_endpoint = None
			while True:
				datagram, sender = transfer_socket.recvfrom(4 + c_tftp_block_size)
				if server_endpoint is None:
					server_endpoint = sender
				elif sender != server_endpoint:
					continue
				if len(datagram) < 4:
					raise OSError(f"{file_name}: a short TFTP datagram")
				opcode, block = struct.unpack_from("!HH", datagram)
				if opcode == c_tftp_error:
					raise hxesp_worm_missing(file_name)
				if opcode != c_tftp_data:
					raise OSError(f"{file_name}: TFTP opcode {opcode}")
				if block == expected_block & 0xffff:
					file_bytes += datagram[4:]
					transfer_socket.sendto(struct.pack("!HH", c_tftp_acknowledge, block),
						server_endpoint)
					expected_block += 1
					if len(datagram) - 4 < c_tftp_block_size:
						return bytes(file_bytes)
				elif block == (expected_block - 1) & 0xffff:
					# The acknowledgement was lost.
					transfer_socket.sendto(struct.pack("!HH", c_tftp_acknowledge, block),
						server_endpoint)
	return read_file


def hxesp_worm_verify(read_file: Callable[[str], bytes], card_names: Optional[Sequence[str]],
		earlier_chains: Sequence[str]) -> List[str]:
	error_messages: List[str] = []
	chain = bytes(32)
	chains_seen: Dict[str, int] = {}
	listed_names: Dict[str, int] = {}
	record_index = 1
	while record_index <= c_record_index_max:
		record_name = hxesp_worm_record_name(record_index)
		try:
			record_bytes = read_file(record_name)
		except hxesp_worm_missing:
			break
		try:
			record_text = record_bytes.decode("ascii")
		except UnicodeDecodeError:
			record_text = ""
		record_match = c_record_pattern.fullmatch(record_text)
		if record_match is None:
			error_messages.append(f"{record_name} is not a record")
			break
		index_text, file_name, size_text, file_hash, record_chain = record_match.groups()
		if int(index_text) != record_index:
			error_messages.append(f"{record_name} has index {index_text}")
			break
		committed_text = record_text[:-(1 + 64 + 1)]
		chain = hashlib.sha256(chain + committed_text.encode("ascii")).digest()
		if chain.hex() != record_chain:
			error_messages.append(f"{record_name} has the wrong chain")
			break
		chains_seen[record_chain] = record_index
		if file_name in listed_names:
			error_messages.append(f"{record_name} names {file_name} again, after "
				f"{hxesp_worm_record_name(listed_names[file_name])}")
		listed_names[file_name] = record_index
		try:
			file_bytes = read_file(file_name)
		except hxesp_worm_missing:
			error_messages.append(f"{file_name} of {record_name} is missing")
		else:
			if len(file_bytes) != int(size_text):
				error_messages.append(f"{file_name} of {record_name} has {len(file_bytes)} bytes, "
					f"not {size_text}")
			elif hashlib.sha256(file_bytes).hexdigest() != file_hash:
				error_messages.append(f"{file_name} of {record_name} has the wrong SHA-256")
		record_index += 1
	record_count = record_index - 1

	# A record after the first missing one means one was deleted.
	if card_names is not None:
		for card_name in sorted(card_names):
			if card_name.startswith("+") and card_name not in (
					hxesp_worm_record_name(listed_index) for listed_index in
					range(1, record_count + 1)):
				error_messages.append(f"{card_name} is past the last record that checks")
			elif not card_name.startswith("+") and card_name not in listed_names:
				print(f"unrecorded: {card_name}")
	else:
		try:
			read_file(hxesp_worm_record_name(record_count + 2))
			error_messages.append(f"{hxesp_worm_record_name(record_count + 1)} is missing")
		except hxesp_worm_missing:
			pass

	for earlier_chain in earlier_chains:
		earlier_index = chains_seen.get(earlier_chain.lower())
		if earlier_index is None:
			error_messages.append(f"no record has chain {earlier_chain}")
		else:
			print(f"chain {earlier_chain} is {hxesp_worm_record_name(earlier_index)}")
	print(f"records {record_count} chain {chain.hex()}")
	return error_messages


def hxesp_worm_verify_main(command_arguments: Sequence[str]) -> int:
	argument_parser = argparse.ArgumentParser(prog="hxesp_worm_verify.py",
		description="Checks hxesp_worm's files against its commit records.")
	argument_parser.add_argument("--chain", action="append", default=[], metavar="<hex>",
		help="a chain printed earlier, which must be one of the records' chains")
	argument_parser.add_argument("--tftp", metavar="<address>",
		help="reads from hxesp_worm over TFTP instead of from a directory")
	argument_parser.add_argument("--timeout", type=float, default=5.0, metavar="<seconds>",
		help="how long to wait for a TFTP datagram")
	argument_parser.add_argument("card_directory", nargs="?", metavar="<card directory>")
	parsed_arguments = argument_parser.parse_args(command_arguments)
	earlier_chains: List[str] = parsed_arguments.chain
	for earlier_chain in earlier_chains:
		if re.fullmatch(r"[0-9a-fA-F]{64}", earlier_chain) is None:
			argument_parser.error(f"{earlier_chain} is not 64 hexadecimal digits")
	tftp_address: Optional[str] = parsed_arguments.tftp
	card_directory: Optional[str] = parsed_arguments.card_directory
	if (tftp_address is None) == (card_directory is None):
		argument_parser.error("give a card directory or --tftp")
	try:
		if card_directory is not None:
			card_names = [entry_name for entry_name in os.listdir(card_directory)
				if os.path.isfile(os.path.join(card_directory, entry_name))]
			error_messages = hxesp_worm_verify(hxesp_worm_directory_reader(card_directory),
				card_names, earlier_chains)
		else:
			assert tftp_address is not None
			error_messages = hxesp_worm_verify(
				hxesp_worm_tftp_reader(tftp_address, parsed_arguments.timeout), None,
				earlier_chains)
	except OSError as read_error:
		print(f"error: {read_error}", file=sys.stderr)
		return 1
	for error_message in error_messages:
		print(f"error: {error_message}", file=sys.stderr)
	return 1 if error_messages else 0


if __name__ == "__main__":
	sys.exit(hxesp_worm_verify_main(sys.argv[1:]))
