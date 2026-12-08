#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// Test suite 1 of the TAP stream, where hxesp_boot reports loading the image
// served over USB. The launched program writes test suite 2 and on.

#include <hx/libhatchet.h>
// The testcases of the suite hxesp_boot in plan order.
enum hxesp_boot_stage : uint8_t {
	// The constructors, the port and hxinit are done.
	hxesp_boot_stage_init,
	hxesp_boot_stage_usb_header,
	// The image is at its load address and is about to be launched.
	hxesp_boot_stage_usb_payload,
	hxesp_boot_stage_count
};

// One subtest. Every stage is reported once in order as an indented testcase.
// The stages not reached fail when it is destroyed.
class hxesp_boot_report {
public:
	hxesp_boot_report(void);

	~hxesp_boot_report();

	// Reports the stage as not ok after a diagnostic comment.
	void fail(hxesp_boot_stage stage_, const char* diagnostic_);

	void pass(hxesp_boot_stage stage_);

private:
	hxesp_boot_report(const hxesp_boot_report&) = delete;
	void operator=(const hxesp_boot_report&) = delete;

	uint8_t m_next_;
	uint8_t m_fail_count_;
};
