# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# The only module that uses pyserial.

import time
from dataclasses import dataclass, field
from typing import Optional

# pyserial is in the ESP-IDF Python environment.
import serial


@dataclass
class tty:
	device_path: str
	partial_line: bytearray = field(default_factory=bytearray)
	serial_port: serial.Serial = field(init=False)

	def __post_init__(self) -> None:
		# A read returns within a tenth of a second so that read_line keeps to
		# its timeout.
		self.serial_port = serial.Serial(self.device_path, timeout=0.1)

	def close(self) -> None:
		self.serial_port.close()

	def read_line(self, timeout_seconds: float) -> Optional[str]:
		deadline_seconds = time.monotonic() + timeout_seconds
		newline_offset = self.partial_line.find(b"\n")
		while newline_offset < 0:
			if time.monotonic() >= deadline_seconds:
				return None
			self.partial_line.extend(self.serial_port.read(max(1, self.serial_port.in_waiting)))
			newline_offset = self.partial_line.find(b"\n")
		line_bytes = self.partial_line[:newline_offset]
		del self.partial_line[:newline_offset + 1]
		return line_bytes.decode("utf-8", "replace").rstrip("\r")

	def reset(self) -> None:
		# The reset idf.py monitor uses. RTS is lowered first because RTS high
		# with DTR going low is how esptool enters the bootloader on chips with
		# USB.
		self.serial_port.rts = False
		self.serial_port.dtr = False
		self.serial_port.rts = True
		time.sleep(0.2)
		self.serial_port.rts = False

	def write(self, reply_frame: bytes) -> None:
		self.serial_port.write(reply_frame)
