// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include <hx/hxfile.hpp>

#include "hxesp_boot_report.hpp"

namespace {

constexpr const char* c_hxesp_boot_stage_names[hxesp_boot_stage_count] = {
	"init", "usb_header", "usb_payload"
};

} // namespace

hxesp_boot_report::hxesp_boot_report(void) : m_next_(hxesp_boot_stage_init), m_fail_count_(0u) {
	hxout << "TAP version 14\n# Subtest: hxesp_boot\n";
}

hxesp_boot_report::~hxesp_boot_report() {
	while(m_next_ != hxesp_boot_stage_count) {
		fail(static_cast<hxesp_boot_stage>(m_next_), "not reached");
	}
	hxout.print("    1..%d\n%s 1 - hxesp_boot\n", static_cast<int>(hxesp_boot_stage_count),
		m_fail_count_ == 0u ? "ok" : "not ok");
}

void hxesp_boot_report::fail(hxesp_boot_stage stage, const char* diagnostic) {
	hxassertf(stage == m_next_ && stage < hxesp_boot_stage_count, "hxesp_boot_report stage %d",
		static_cast<int>(stage));
	hxout.print("    # %s\n    not ok %d - %s\n", diagnostic, stage + 1,
		c_hxesp_boot_stage_names[stage]);
	++m_next_;
	++m_fail_count_;
}

void hxesp_boot_report::pass(hxesp_boot_stage stage) {
	hxassertf(stage == m_next_ && stage < hxesp_boot_stage_count, "hxesp_boot_report stage %d",
		static_cast<int>(stage));
	hxout.print("    ok %d - %s\n", stage + 1, c_hxesp_boot_stage_names[stage]);
	++m_next_;
}
