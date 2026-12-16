# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# Checks the uploads of hxesp_worm against its commit records, from a copy of
# the TF card or over TFTP. hxesp_worm_store.hpp describes the records and the
# uploads.
#
# Every record must be there from +00000001 on, with no gap, and rebuild to the
# same line and chain. Each archive's record must follow its manifest's, as
# hxesp_worm takes them. Every file a record names must have its size and
# SHA-256. A chain given with --chain must be the chain of one of the records,
# which shows that no record up to it changed since it was taken. The last line
# printed is the chain to give next time. With --listings each manifest must be
# the JSON hxesp_worm_pack.py describes, and name its archive's size and
# SHA-256 and list its members, which the device never checks.
#
# --after <index>:<hex> checks only the records after the one with that index,
# which must still have that chain, as the last line printed gives them. It
# reads over TFTP, and checks no manifest named before them with --listings.
#
# A copy of the card also shows the files no record names, which are the
# partial files of transfers that did not finish. TFTP cannot list them. A
# manifest whose archive never came is shown, and is no error.
#
# usage: hxesp_worm_verify.py [--chain <hex>]... [--listings]
#   (<card directory> | --tftp <address> [--after <index>:<hex>])

import argparse
import datetime
import hashlib
import json
import os
import re
import sys
from typing import Callable, Dict, Final, List, Optional, Sequence, Set

# hxesp_worm_pack.py and hxesp_worm_tftp.py are next to this file. -I leaves
# this folder off the path.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hxesp_worm_pack  # noqa: E402
import hxesp_worm_tftp  # noqa: E402

c_record_pattern: Final = re.compile(
	r"hxesp_worm 2 (0|[1-9][0-9]{0,9}) ([0-9A-F]{8})\.(TXT|TXZ) (0|[1-9][0-9]{0,19}) "
	r"([0-9a-f]{64}) ([0-9a-f]{64})\n")
c_record_index_max: Final = 99999999
c_records_per_folder: Final = 1000


def hxesp_worm_record_name(record_index: int) -> str:
	return f"+{record_index:08d}"


def hxesp_worm_record_path(record_index: int) -> str:
	return f"+{record_index // c_records_per_folder:05d}/{hxesp_worm_record_name(record_index)}"


def hxesp_worm_upload_path(file_name: str) -> str:
	upload_time = datetime.datetime.fromtimestamp(int(file_name[:8], 16), datetime.timezone.utc)
	return f"{upload_time.year:04d}{upload_time.month:02d}/{file_name}"


class hxesp_worm_missing(Exception):
	pass


# Returns why the manifest does not describe the archive, or None.
def hxesp_worm_manifest_fault(manifest_bytes: bytes, archive_bytes: bytes) -> Optional[str]:
	try:
		manifest = json.loads(manifest_bytes.decode("utf-8"))
	except ValueError as manifest_error:
		return f"is not JSON: {manifest_error}"
	if not isinstance(manifest, dict) or manifest.get("format") != hxesp_worm_pack.c_manifest_format:
		return "is not a manifest"
	if manifest.get("archive") != {"size": len(archive_bytes),
			"sha256": hashlib.sha256(archive_bytes).hexdigest()}:
		return "names another archive"
	try:
		archive_entries = hxesp_worm_pack.hxesp_worm_entries(archive_bytes)
	except Exception as archive_error:  # noqa: BLE001 Any fault in the archive.
		return f"has an archive that does not open: {archive_error}"
	if manifest.get("entries") != archive_entries:
		return "lists other members than its archive's"
	return None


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


def hxesp_worm_tftp_reader(server_address: str, wait_seconds: float) -> Callable[[str], bytes]:
	# Asks for the largest blocks and a window. ERROR 1 is a file that is not
	# there. Any other ERROR fails the check.
	def read_file(file_name: str) -> bytes:
		try:
			return hxesp_worm_tftp.hxesp_worm_tftp_get(server_address, file_name,
				wait_seconds=wait_seconds)
		except hxesp_worm_tftp.hxesp_worm_tftp_error as tftp_error:
			if tftp_error.error_code != 1:
				raise OSError(f"{file_name}: {tftp_error}") from tftp_error
			raise hxesp_worm_missing(file_name) from tftp_error
	return read_file


# Returns the fields of a record, or None when it is not one.
def hxesp_worm_record_fields(record_bytes: bytes) -> Optional[Sequence[str]]:
	try:
		record_match = c_record_pattern.fullmatch(record_bytes.decode("ascii"))
	except UnicodeDecodeError:
		return None
	return None if record_match is None else record_match.groups()


# after_index and after_chain are --after's, or 0 and "".
def hxesp_worm_verify(read_file: Callable[[str], bytes], card_paths: Optional[Sequence[str]],
		earlier_chains: Sequence[str], check_listings: bool, after_index: int = 0,
		after_chain: str = "") -> List[str]:
	error_messages: List[str] = []
	chain = bytes(32)
	chains_seen: Dict[str, int] = {}
	recorded_paths: Set[str] = set()
	# The last upload's manifest, when its archive may come next, and its bytes
	# when they check.
	open_manifest: Optional[str] = None
	manifest_bytes: Optional[bytes] = None
	record_index = 1
	if after_index > 0:
		record_name = hxesp_worm_record_name(after_index)
		try:
			record_fields = hxesp_worm_record_fields(read_file(record_name))
		except hxesp_worm_missing:
			return [f"{record_name} is missing"]
		if (record_fields is None or int(record_fields[0]) != after_index
				or record_fields[5] != after_chain.lower()):
			return [f"{record_name} no longer has chain {after_chain}"]
		chain = bytes.fromhex(record_fields[5])
		chains_seen[record_fields[5]] = after_index
		if record_fields[2] == "TXT":
			open_manifest = f"{record_fields[1]}.TXT"
		record_index = after_index + 1
	while record_index <= c_record_index_max:
		record_name = hxesp_worm_record_name(record_index)
		try:
			record_bytes = read_file(record_name)
		except hxesp_worm_missing:
			break
		record_fields = hxesp_worm_record_fields(record_bytes)
		if record_fields is None:
			error_messages.append(f"{record_name} is not a record")
			break
		index_text, time_text, extension, size_text, file_hash, record_chain = record_fields
		file_name = f"{time_text}.{extension}"
		if int(index_text) != record_index:
			error_messages.append(f"{record_name} has index {index_text}")
			break
		committed_text = record_bytes.decode("ascii")[:-(1 + 64 + 1)]
		chain = hashlib.sha256(chain + committed_text.encode("ascii")).digest()
		if chain.hex() != record_chain:
			error_messages.append(f"{record_name} has the wrong chain")
			break
		chains_seen[record_chain] = record_index
		recorded_paths.add(hxesp_worm_record_path(record_index))
		recorded_paths.add(hxesp_worm_upload_path(file_name))

		# The manifest an archive is checked against with --listings.
		archive_manifest: Optional[bytes] = None
		if extension == "TXT":
			if open_manifest is not None:
				print(f"no archive: {open_manifest}")
		elif open_manifest != f"{time_text}.TXT":
			error_messages.append(f"{record_name}: {file_name} does not follow its manifest")
		else:
			archive_manifest = manifest_bytes
		open_manifest = file_name if extension == "TXT" else None
		manifest_bytes = None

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
			elif extension == "TXT":
				manifest_bytes = file_bytes
			elif check_listings and archive_manifest is not None:
				manifest_fault = hxesp_worm_manifest_fault(archive_manifest, file_bytes)
				if manifest_fault is not None:
					error_messages.append(f"the manifest of {file_name} {manifest_fault}")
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
		help="checks each manifest against its archive")
	argument_parser.add_argument("--tftp", metavar="<address>",
		help="reads from hxesp_worm over TFTP instead of from a directory")
	argument_parser.add_argument("--after", metavar="<index>:<hex>",
		help="checks only the records after one printed earlier, with --tftp")
	argument_parser.add_argument("--timeout", type=float,
		default=hxesp_worm_tftp.c_tftp_wait_seconds, metavar="<seconds>",
		help="how long to wait for a TFTP datagram before asking again")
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
	after_index = 0
	after_chain = ""
	if parsed_arguments.after is not None:
		after_match = re.fullmatch(r"([1-9][0-9]{0,7}):([0-9a-fA-F]{64})", parsed_arguments.after)
		if after_match is None:
			argument_parser.error(f"{parsed_arguments.after} is not <index>:<hex>")
		if tftp_address is None:
			argument_parser.error("--after reads over TFTP")
		after_index, after_chain = int(after_match.group(1)), after_match.group(2)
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
				earlier_chains, parsed_arguments.listings, after_index, after_chain)
	except OSError as read_error:
		print(f"error: {read_error}", file=sys.stderr)
		return 1
	for error_message in error_messages:
		print(f"error: {error_message}", file=sys.stderr)
	return 1 if error_messages else 0


if __name__ == "__main__":
	sys.exit(hxesp_worm_verify_main(sys.argv[1:]))
