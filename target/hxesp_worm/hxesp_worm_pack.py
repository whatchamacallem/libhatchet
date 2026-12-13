# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# Makes an upload for hxesp_worm: an xz compressed tar archive of the files and
# folders given, and its manifest. They are named by the time as 8 uppercase
# hexadecimal digits of Unix time, such as 69A1B2C3.TXT and 69A1B2C3.TXZ, and
# are sent in that order. hxesp_worm puts both in the folder of their month,
# such as 202612, and never reads either. hxesp_worm_store.hpp describes the
# store.
#
# The manifest is JSON, in a .TXT so it opens as text anywhere. A client can
# fetch it alone to show what the archive holds:
#
#   {
#    "format": "hxesp_worm manifest 1",
#    "archive": {"size": 1234, "sha256": "<64 lowercase hex digits>"},
#    "entries": [
#     {"path": "photos", "type": "dir", "size": 0, "mode": "0755", "mtime": 1790000000},
#     {"path": "photos/a.jpg", "type": "file", "size": 5120, "mode": "0644", "mtime": 1790000000},
#     {"path": "photos/b.jpg", "type": "symlink", "size": 0, "mode": "0777", "mtime": 1790000000,
#      "target": "a.jpg"}
#    ]
#   }
#
# with one entry per member of the archive, in its order. "type" is file, dir,
# symlink, hardlink or other, and links have a "target". "mode" is 4 octal
# digits and "mtime" is in Unix seconds. The manifest is UTF-8, and a byte of a
# name that is not UTF-8 is written as \udc80 to \udcff. hxesp_worm_verify.py
# --listings checks each manifest against its archive.
#
# usage: hxesp_worm_pack.py [--time <seconds>] [--output <folder>] <path>...

import argparse
import hashlib
import io
import json
import os
import sys
import tarfile
import time
from typing import Dict, Final, List, Sequence, Tuple, Union

c_manifest_format: Final = "hxesp_worm manifest 1"
c_time_max: Final = 0xFFFFFFFF

hxesp_worm_entry = Dict[str, Union[str, int]]


def hxesp_worm_upload_names(upload_time: int) -> Tuple[str, str]:
	return f"{upload_time:08X}.TXT", f"{upload_time:08X}.TXZ"


def hxesp_worm_entries(archive_bytes: bytes) -> List[hxesp_worm_entry]:
	archive_entries: List[hxesp_worm_entry] = []
	with tarfile.open(fileobj=io.BytesIO(archive_bytes), mode="r:xz") as archive:
		for member in archive:
			if member.isfile():
				member_type = "file"
			elif member.isdir():
				member_type = "dir"
			elif member.issym():
				member_type = "symlink"
			elif member.islnk():
				member_type = "hardlink"
			else:
				member_type = "other"
			archive_entry: hxesp_worm_entry = {"path": member.name, "type": member_type,
				"size": member.size, "mode": f"{member.mode & 0o7777:04o}",
				"mtime": int(member.mtime)}
			if member.issym() or member.islnk():
				archive_entry["target"] = member.linkname
			archive_entries.append(archive_entry)
	return archive_entries


def hxesp_worm_manifest(archive_bytes: bytes) -> bytes:
	archive_summary = {"size": len(archive_bytes),
		"sha256": hashlib.sha256(archive_bytes).hexdigest()}
	# One entry per line, so the manifest reads well as text.
	manifest_lines = ["{", f' "format": {json.dumps(c_manifest_format)},',
		f' "archive": {json.dumps(archive_summary)},', ' "entries": [',
		",\n".join("  " + json.dumps(archive_entry, ensure_ascii=False)
			for archive_entry in hxesp_worm_entries(archive_bytes)),
		" ]", "}"]
	# tarfile gives a byte of a name that is not UTF-8 as a lone surrogate.
	# UTF-8 has no encoding of one, and backslashreplace writes it as the JSON
	# escape that stands for it.
	return ("\n".join(manifest_lines) + "\n").encode("utf-8", "backslashreplace")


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
