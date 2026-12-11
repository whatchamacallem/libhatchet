# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# Checks the uploads of hxesp_worm against its commit records, from a copy of
# the TF card or over TFTP. hxesp_worm_store.hpp describes the records and the
# uploads.
#
# Every record must be there from +00000001 on, with no gap, and rebuild to the
# same line and chain. The uploads must be in the order hxesp_worm takes them,
# each archive with the size and SHA-256 its manifest's first line gives. Every
# file a record names must have its size and SHA-256. A chain given with
# --chain must be the chain of one of the records, which shows that no record
# up to it changed since it was taken. The last line printed is the chain to
# give next time. With --listings each manifest's list must match its archive,
# which the device never checks.
#
# A copy of the card also shows the files no record names, which are the
# partial files of transfers that did not finish or did not check. TFTP cannot
# list them. A manifest whose archive never came is shown, and is no error.
#
# usage: hxesp_worm_verify.py [--chain <hex>]... [--listings]
#   (<card directory> | --tftp <address>)

import argparse
import datetime
import hashlib
import os
import re
import socket
import struct
import sys
from typing import Callable, Dict, Final, List, Optional, Sequence, Set

# hxesp_worm_pack.py is next to this file. -I leaves this folder off the path.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hxesp_worm_pack  # noqa: E402

c_record_pattern: Final = re.compile(
	r"hxesp_worm 2 (0|[1-9][0-9]{0,9}) ([0-9A-F]{8})\.(MAN|TXZ) (0|[1-9][0-9]{0,19}) "
	r"([0-9a-f]{64}) ([0-9a-f]{64})\n")
c_manifest_pattern: Final = re.compile(
	rb"hxesp_worm manifest 1 (0|[1-9][0-9]{0,19}) ([0-9a-f]{64})\n")
c_record_index_max: Final = 99999999
c_records_per_folder: Final = 1000
# HXESP_WORM_STORE_MANIFEST_MAX.
c_manifest_max: Final = 1024 * 1024

# TFTP's opcodes, RFC 1350.
c_tftp_read: Final = 1
c_tftp_data: Final = 3
c_tftp_acknowledge: Final = 4
c_tftp_error: Final = 5
c_tftp_block_size: Final = 512
c_tftp_port: Final = 69


def hxesp_worm_record_name(record_index: int) -> str:
	return f"+{record_index:08d}"


def hxesp_worm_record_path(record_index: int) -> str:
	return f"+{record_index // c_records_per_folder:05d}/{hxesp_worm_record_name(record_index)}"


def hxesp_worm_upload_path(file_name: str) -> str:
	upload_time = datetime.datetime.fromtimestamp(int(file_name[:8], 16), datetime.timezone.utc)
	return f"{upload_time.year:04d}{upload_time.month:02d}/{file_name}"


class hxesp_worm_missing(Exception):
	pass


# Reads a file by the name hxesp_worm takes, an upload's or a record's.
def hxesp_worm_directory_reader(card_directory: str) -> Callable[[str], bytes]:
	def read_file(file_name: str) -> bytes:
		card_path = hxesp_worm_record_path(int(file_name[1:])) if file_name.startswith("+") \
			else hxesp_worm_upload_path(file_name)
		try:
			with open(os.path.join(card_directory, card_path), "rb") as file_stream:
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


def hxesp_worm_verify(read_file: Callable[[str], bytes], card_paths: Optional[Sequence[str]],
		earlier_chains: Sequence[str], check_listings: bool) -> List[str]:
	error_messages: List[str] = []
	chain = bytes(32)
	chains_seen: Dict[str, int] = {}
	recorded_paths: Set[str] = set()
	last_time = -1
	# The last upload's manifest, when its archive may follow.
	open_manifest: Optional[str] = None
	expected_size = 0
	expected_hash = ""
	expected_listing = b""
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
		index_text, time_text, extension, size_text, file_hash, record_chain = record_match.groups()
		file_name = f"{time_text}.{extension}"
		upload_time = int(time_text, 16)
		if int(index_text) != record_index:
			error_messages.append(f"{record_name} has index {index_text}")
			break
		committed_text = record_text[:-(1 + 64 + 1)]
		chain = hashlib.sha256(chain + committed_text.encode("ascii")).digest()
		if chain.hex() != record_chain:
			error_messages.append(f"{record_name} has the wrong chain")
			break
		chains_seen[record_chain] = record_index
		recorded_paths.add(hxesp_worm_record_path(record_index))
		recorded_paths.add(hxesp_worm_upload_path(file_name))

		if extension == "MAN":
			if upload_time <= last_time:
				error_messages.append(f"{record_name}: {file_name} is not later than the last upload")
			if open_manifest is not None:
				print(f"no archive: {open_manifest}")
			open_manifest = file_name
			# Set from the manifest's bytes below, when they check.
			expected_size = -1
			expected_hash = ""
		else:
			if open_manifest != f"{time_text}.MAN":
				error_messages.append(f"{record_name}: {file_name} does not follow its manifest")
			elif expected_size < 0:
				error_messages.append(f"{record_name}: {file_name}'s manifest does not check")
			elif int(size_text) != expected_size or file_hash != expected_hash:
				error_messages.append(f"{record_name}: {file_name} is not the archive its manifest names")
			open_manifest = None
		last_time = upload_time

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
			elif extension == "MAN":
				manifest_match = c_manifest_pattern.match(file_bytes)
				if manifest_match is None or len(file_bytes) > c_manifest_max:
					error_messages.append(f"{file_name} of {record_name} is not a manifest")
				else:
					expected_size = int(manifest_match.group(1))
					expected_hash = manifest_match.group(2).decode("ascii")
					expected_listing = file_bytes[manifest_match.end():]
			elif check_listings:
				try:
					listing = hxesp_worm_pack.hxesp_worm_listing(file_bytes).encode("utf-8",
						"surrogateescape")
				except Exception as archive_error:  # noqa: BLE001 Any fault in the archive.
					error_messages.append(f"{file_name} of {record_name} does not open: {archive_error}")
				else:
					if listing != expected_listing:
						error_messages.append(f"{file_name} of {record_name} differs from its "
							"manifest's list")
		record_index += 1
	record_count = record_index - 1
	if open_manifest is not None:
		print(f"no archive yet: {open_manifest}")

	# A record after the first missing one means one was deleted.
	if card_paths is not None:
		for card_path in sorted(card_paths):
			if card_path in recorded_paths:
				continue
			if card_path.startswith("+"):
				error_messages.append(f"{card_path} is past the last record that checks")
			else:
				print(f"unrecorded: {card_path}")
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
		description="Checks hxesp_worm's uploads against its commit records.")
	argument_parser.add_argument("--chain", action="append", default=[], metavar="<hex>",
		help="a chain printed earlier, which must be one of the records' chains")
	argument_parser.add_argument("--listings", action="store_true",
		help="checks each manifest's list against its archive")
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
			card_paths = [os.path.relpath(os.path.join(folder_path, file_name), card_directory)
				.replace(os.sep, "/") for folder_path, _, file_names in os.walk(card_directory)
				for file_name in file_names]
			error_messages = hxesp_worm_verify(hxesp_worm_directory_reader(card_directory),
				card_paths, earlier_chains, parsed_arguments.listings)
		else:
			assert tftp_address is not None
			error_messages = hxesp_worm_verify(
				hxesp_worm_tftp_reader(tftp_address, parsed_arguments.timeout), None,
				earlier_chains, parsed_arguments.listings)
	except OSError as read_error:
		print(f"error: {read_error}", file=sys.stderr)
		return 1
	for error_message in error_messages:
		print(f"error: {error_message}", file=sys.stderr)
	return 1 if error_messages else 0


if __name__ == "__main__":
	sys.exit(hxesp_worm_verify_main(sys.argv[1:]))
