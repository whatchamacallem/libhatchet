# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# The host of hxesp_boot. Resets the board, serves the files it asks for and
# judges the one TAP document that hxesp_boot starts and the launched program
# ends. A program that asks for nothing is judged the same way, so it also runs
# a board without hxesp_boot.

import argparse
import pathlib
import sys
from typing import Final, Iterator, NamedTuple, Sequence

# Before the first import that is not from the standard library.
sys.pycache_prefix = str(pathlib.Path(__file__).resolve().parents[3] / "cache" / "__pycache__")

import hxesp_boot_files
import hxesp_boot_link
import hxesp_boot_tty
import hxtap_consumer

# Matches HXESP_BOOT_IMAGE_NAME.
c_hxesp_boot_image_name: Final = "hxesp_boot.hxb"


class hxesp_boot_server_options(NamedTuple):
	device_path: str
	root_directory: str
	# Seconds the board may write nothing before it is taken to have crashed.
	timeout_seconds: float
	# Refuses the image so hxesp_boot launches its gold slot.
	gold_run: bool
	expected_failure_count: int


def hxesp_boot_parse_options(command_arguments: Sequence[str]) -> hxesp_boot_server_options:
	argument_parser = argparse.ArgumentParser()
	argument_parser.add_argument("--port", required=True, metavar="<tty>")
	argument_parser.add_argument("--root", default=".", metavar="<dir>")
	argument_parser.add_argument("--timeout", type=float, default=60.0, metavar="<seconds>")
	argument_parser.add_argument("--gold-run", action="store_true")
	argument_parser.add_argument("--expected-failures", type=int, default=0, metavar="<count>")
	parsed_arguments = argument_parser.parse_args(command_arguments)
	return hxesp_boot_server_options(parsed_arguments.port, parsed_arguments.root,
		parsed_arguments.timeout, parsed_arguments.gold_run, parsed_arguments.expected_failures)


def hxesp_boot_serve(serial_port: hxesp_boot_tty.tty, file_service: hxesp_boot_files.file_service,
		server_options: hxesp_boot_server_options) -> Iterator[str]:
	"""Yields the lines that are not requests until the board goes quiet."""
	while True:
		log_line = serial_port.read_line(server_options.timeout_seconds)
		if log_line is None:
			return
		link_request = hxesp_boot_link.parse(log_line)
		if link_request is not None:
			if (server_options.gold_run
					and link_request.operation_arguments[:1] == (c_hxesp_boot_image_name,)):
				link_reply = hxesp_boot_link.reply(hxesp_boot_link.status.not_found, b"")
			else:
				link_reply = file_service.serve(link_request)
			serial_port.write(hxesp_boot_link.frame(link_request, link_reply))
			continue
		if log_line.startswith("TAP version"):
			file_service.reset()
		yield log_line


def main(command_arguments: Sequence[str]) -> int:
	server_options = hxesp_boot_parse_options(command_arguments)
	serial_port = hxesp_boot_tty.tty(server_options.device_path)
	file_service = hxesp_boot_files.file_service(server_options.root_directory)
	try:
		serial_port.reset()
		if not hxtap_consumer.consume_stream(
				hxesp_boot_serve(serial_port, file_service, server_options),
				server_options.expected_failure_count):
			return 1
		return 0
	finally:
		serial_port.close()


if __name__ == "__main__":
	sys.exit(main(sys.argv[1:]))
