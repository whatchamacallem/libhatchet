// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The portable part of hxesp_boot. The host is reached through hxfile alone.

#include <hx/hxexpected.hpp>
#include <hx/hxfile.hpp>

#include "hxesp_boot.hpp"
#include "hxesp_boot_platform.hpp"
#include "hxesp_boot_report.hpp"

namespace {

// Returns the header of the gold image after loading its payload. The gold slot
// is loaded without testcases and holds a header at offset 0 and the payload
// after it. The launched gold image continues the document after test suite 1
// failed. Bailing out ends it instead.
hxexpected<hxesp_boot_image_header> hxesp_gold_load(const hxesp_boot_memory& memory) {
	hxexpected<hxesp_boot_image_header> header(false);
	const char* bail_reason = hxnull;
	if(hxesp_boot_flash_read(0u, &*header, sizeof *header) != sizeof *header) {
		bail_reason = "header not read";
	}
	else if(!header->valid()) {
		bail_reason = "header not valid";
	}
	else if(!header->loadable(memory)) {
		bail_reason = "header not loadable";
	}
	else if(hxesp_boot_flash_read(sizeof *header, reinterpret_cast<void*>(header->load_address),
			header->payload_size) != header->payload_size) {
		bail_reason = "payload not read";
	}
	else if(!header->verified()) {
		bail_reason = "payload not verified";
	}
	if(bail_reason != hxnull) {
		hxout.print("Bail out! gold slot %s\n", bail_reason);
		header.reset();
	}
	return header;
}

// Returns the header of the image served over USB after loading its payload.
// Reports test suite 1.
hxexpected<hxesp_boot_image_header> hxesp_usb_load(const hxesp_boot_memory& memory) {
	hxexpected<hxesp_boot_image_header> header;
	hxesp_boot_report report;
	report.pass(hxesp_boot_stage_init);

	const auto fail = [&](hxesp_boot_stage stage, const char* diagnostic) {
		report.fail(stage, diagnostic);
		header.reset();
	};

	hxfile file(hxfile::open_mode_in, HXESP_BOOT_IMAGE_NAME);
	if(!file) {
		fail(hxesp_boot_stage_usb_header, HXESP_BOOT_IMAGE_NAME " not opened");
		return header;
	}
	header = file.expect<hxesp_boot_image_header>();
	if(!header) {
		fail(hxesp_boot_stage_usb_header, HXESP_BOOT_IMAGE_NAME " header not read");
		return header;
	}
	if(!header->valid()) {
		fail(hxesp_boot_stage_usb_header, HXESP_BOOT_IMAGE_NAME " header not valid");
		return header;
	}
	if(!header->loadable(memory)) {
		fail(hxesp_boot_stage_usb_header, HXESP_BOOT_IMAGE_NAME " header not loadable");
		return header;
	}
	report.pass(hxesp_boot_stage_usb_header);

	if(file.read(reinterpret_cast<void*>(header->load_address),
			memory.ram_end - header->load_address, header->payload_size)
			!= header->payload_size) {
		fail(hxesp_boot_stage_usb_payload, HXESP_BOOT_IMAGE_NAME " payload not read");
		return header;
	}
	if(!header->verified()) {
		fail(hxesp_boot_stage_usb_payload, HXESP_BOOT_IMAGE_NAME " payload not verified");
		return header;
	}
	report.pass(hxesp_boot_stage_usb_payload);
	return header;
}

} // namespace

// These are the rules for automated verification runs of hxesp_boot and the
// programs it launches. hxesp_boot is a debug tool. A run passes if and only if
// the image served over USB is loaded and run and every test it reports
// passes. Test suite 1 is loading that image. When it fails the run has failed,
// but the image in the gold slot is still launched to show that it can be. That
// is not a testcase. A gold slot that does not load bails out. A gold image
// that passes all of its tests ends a complete document whose one failure is
// test suite 1.
void hxesp_boot_main(void) {
	hxinit();

	const hxesp_boot_memory memory = hxesp_boot_memory_map();
	const hxexpected<hxesp_boot_image_header> header = hxesp_usb_load(memory).or_else([&memory] {
		return hxesp_gold_load(memory);
	});

	// The output is on its way to the host before the restart because nothing
	// is reported after it.
	hxout.flush();
	if(header) {
		hxesp_boot_launch(*header);
	}
}
