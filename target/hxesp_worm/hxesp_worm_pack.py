# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# Makes an upload for hxesp_worm: an xz compressed tar archive of the files and
# folders given, and its manifest. hxesp_worm_store.hpp describes both. They are
# named by the time as 8 uppercase hexadecimal digits of Unix time, such as
# 69A1B2C3.MAN and 69A1B2C3.TXZ, and are sent in that order. The time has to be
# later than the last upload's, which hxesp_worm refuses otherwise.
#
# The manifest's first line is
#
#   hxesp_worm manifest 1 <archive size> <archive sha256>
#
# and each line after it is one member of the archive:
#
#   <kind> <mode> <size> <modified> <name>
#
# with <kind> f for a file, d for a folder, l for a symbolic link and o for
# anything else, <mode> as 4 octal digits, <size> in bytes, <modified> in Unix
# seconds and <name> as the archive has it, with '\' written as '\\' and a line
# break as '\n'. hxesp_worm_verify.py --listings checks each list against its
# archive.
#
# usage: hxesp_worm_pack.py [--time <seconds>] [--output <folder>] <path>...

import argparse
import hashlib
import io
import os
import sys
import tarfile
import time
from typing import Final, List, Sequence, Tuple

c_manifest_tag: Final = "hxesp_worm manifest 1"
# HXESP_WORM_STORE_MANIFEST_MAX.
c_manifest_max: Final = 1024 * 1024
c_time_max: Final = 0xFFFFFFFF


def hxesp_worm_upload_names(upload_time: int) -> Tuple[str, str]:
	return f"{upload_time:08X}.MAN", f"{upload_time:08X}.TXZ"


def hxesp_worm_listing(archive_bytes: bytes) -> str:
	listing_lines: List[str] = []
	with tarfile.open(fileobj=io.BytesIO(archive_bytes), mode="r:xz") as archive:
		for member in archive:
			if member.isfile():
				member_kind = "f"
			elif member.isdir():
				member_kind = "d"
			elif member.issym():
				member_kind = "l"
			else:
				member_kind = "o"
			member_name = member.name.replace("\\", "\\\\").replace("\n", "\\n")
			listing_lines.append(f"{member_kind} {member.mode & 0o7777:04o} {member.size} "
				f"{int(member.mtime)} {member_name}\n")
	return "".join(listing_lines)


def hxesp_worm_manifest(archive_bytes: bytes) -> bytes:
	archive_hash = hashlib.sha256(archive_bytes).hexdigest()
	manifest_text = (f"{c_manifest_tag} {len(archive_bytes)} {archive_hash}\n"
		+ hxesp_worm_listing(archive_bytes))
	return manifest_text.encode("utf-8", "surrogateescape")


def hxesp_worm_pack(paths: Sequence[str]) -> bytes:
	archive_stream = io.BytesIO()
	with tarfile.open(fileobj=archive_stream, mode="w:xz", format=tarfile.PAX_FORMAT) as archive:
		for path in paths:
			archive.add(path, arcname=os.path.basename(os.path.normpath(path)))
	return archive_stream.getvalue()


def hxesp_worm_pack_main(command_arguments: Sequence[str]) -> int:
	argument_parser = argparse.ArgumentParser(prog="hxesp_worm_pack.py",
		description="Makes an archive and its manifest to upload to hxesp_worm.")
	argument_parser.add_argument("--time", type=int, default=None, metavar="<seconds>",
		help="the Unix time that names the upload, now by default")
	argument_parser.add_argument("--output", default=".", metavar="<folder>",
		help="where the two files go")
	argument_parser.add_argument("paths", nargs="+", metavar="<path>")
	parsed_arguments = argument_parser.parse_args(command_arguments)
	upload_time: int = parsed_arguments.time if parsed_arguments.time is not None else int(
		time.time())
	if not 0 <= upload_time <= c_time_max:
		argument_parser.error(f"{upload_time} is not a 32 bit Unix time")
	archive_bytes = hxesp_worm_pack(parsed_arguments.paths)
	manifest_bytes = hxesp_worm_manifest(archive_bytes)
	if len(manifest_bytes) > c_manifest_max:
		print(f"error: the manifest has {len(manifest_bytes)} bytes, more than {c_manifest_max}",
			file=sys.stderr)
		return 1
	manifest_name, archive_name = hxesp_worm_upload_names(upload_time)
	output_folder: str = parsed_arguments.output
	# Neither file may exist already, like on hxesp_worm.
	for file_name, file_bytes in ((manifest_name, manifest_bytes), (archive_name, archive_bytes)):
		with open(os.path.join(output_folder, file_name), "xb") as file_stream:
			file_stream.write(file_bytes)
	print(manifest_name)
	print(archive_name)
	return 0


if __name__ == "__main__":
	sys.exit(hxesp_worm_pack_main(sys.argv[1:]))
