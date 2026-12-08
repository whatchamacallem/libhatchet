// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// This is the hxesp_boot version. Named files are read only and are served by
// the host over the link.

#include <hx/hxfile.hpp>

//#if (HX_USE_FILE_IO) == 3

#include <hx/hxarray.hpp>
#include <hx/hxutility.h>

#include "hxesp_boot_link.hpp"
#include "hxesp_boot_port.hpp"

#include <stdio.h>

#if !defined HXESP_BOOT_FILE_MAX
#define HXESP_BOOT_FILE_MAX 4
#endif

HX_NS_BEGIN_

namespace {

class hxesp_boot_open_file {
public:
	// Empty when closed.
	char name[HXESP_BOOT_LINK_NAME_MAX + 1u] = { };
	size_t size = 0u;
	size_t position = 0u;
};

hxarray<hxesp_boot_open_file, HXESP_BOOT_FILE_MAX> s_open_files;

// It is empty, so reading hxin fails at its end.
hxesp_boot_open_file s_port_file;

} // namespace {

hxfile hxin(hxfile::open_mode_in, reinterpret_cast<intptr_t>(&s_port_file));
hxfile hxout(hxfile::open_mode_out, reinterpret_cast<intptr_t>(&s_port_file));
hxfile hxerr(hxfile::open_mode_out, reinterpret_cast<intptr_t>(&s_port_file));
hxfile hxdev_null(hxfile::open_mode_out, static_cast<intptr_t>(0));

hxfile::hxfile(void) noexcept {
	::memset(static_cast<void*>(this), 0x00, sizeof *this);
}

hxfile::hxfile(uint8_t mode, intptr_t file) noexcept : hxfile() {
	m_file_pimpl_ = file;
	m_open_mode_ = mode;
}

hxfile::hxfile(uint8_t mode, const char* filename, ...) : hxfile() {
	va_list args; // NOLINT(cppcoreguidelines-init-variables)
	va_start(args, filename);
	openv_(mode, filename, args);
	va_end(args);
}

hxfile::hxfile(hxfile&& file) noexcept {
	hxassertf(this != &file, "self_copy");
	::memcpy(static_cast<void*>(this), static_cast<const void*>(&file), sizeof file);
	::memset(static_cast<void*>(&file), 0x00, sizeof file);
}

hxfile::~hxfile() {
	close();
}

void hxfile::operator=(hxfile&& file) noexcept {
	hxassertf(this != &file, "self_copy");
	close();
	::memcpy(static_cast<void*>(this), static_cast<const void*>(&file), sizeof file);
	::memset(static_cast<void*>(&file), 0x00, sizeof file);
}

hxfile::operator bool(void) const {
	return (m_file_pimpl_ != 0) && !m_fail_;
}

bool hxfile::open(uint8_t mode, const char* filename, ...) {
	close();

	va_list args; // NOLINT(cppcoreguidelines-init-variables)
	va_start(args, filename);
	const bool result = openv_(mode, filename, args);
	va_end(args);
	return result;
}

bool hxfile::openv_(uint8_t mode, const char* filename, va_list args) {
	hxassertf(m_file_pimpl_ == 0, "sys_err");

	m_open_mode_ = mode;

	const int access = mode & (hxfile::open_mode_in | hxfile::open_mode_out);
	if(access != hxfile::open_mode_in) {
		hxassert_hard(access == hxfile::open_mode_none || (mode & hxfile::open_mode_asserts) == 0u,
			"read_only %s", filename);
		m_fail_ = true;
		return false;
	}

	hxesp_boot_open_file* const file = s_open_files.find_if([](const hxesp_boot_open_file& x) {
		return x.name[0] == '\0';
	});
	hxassert_hard(file != s_open_files.end() || (mode & hxfile::open_mode_asserts) == 0u,
		"HXESP_BOOT_FILE_MAX %s", filename);
	if(file == s_open_files.end()) {
		m_fail_ = true;
		return false;
	}

	const int name_size = ::vsnprintf(file->name, sizeof file->name, filename, args);
	hxassertf(name_size > 0 && name_size <= static_cast<int>(HXESP_BOOT_LINK_NAME_MAX),
		"hxlink name %s", file->name); (void)name_size;
	for(const char* it = file->name; *it != '\0'; ++it) {
		hxassertf(*it > ' ' && *it <= '~', "hxlink name %s", file->name);
	}

	uint32_t size = 0u;
	const bool found = hxesp_boot_link_call(&size, sizeof size, "size %s", file->name)
		== sizeof size;
	hxassert_hard(found || (mode & hxfile::open_mode_asserts) == 0u, "hxlink size %s", file->name);
	if(!found) {
		file->name[0] = '\0';
		m_fail_ = true;
		return false;
	}

	file->size = size;
	file->position = 0u;
	m_file_pimpl_ = reinterpret_cast<intptr_t>(file);
	m_owns_ = true;
	return true;
}

void hxfile::close(void) {
	if(m_owns_) {
		reinterpret_cast<hxesp_boot_open_file*>(m_file_pimpl_)->name[0] = '\0';
	}
	::memset(static_cast<void*>(this), 0x00, sizeof *this);
}

bool hxfile::is_open(void) const {
	return m_file_pimpl_ != 0;
}

void hxfile::clear(void) {
	m_fail_ = false;
	m_eof_ = false;
}

size_t hxfile::get_pos(void) const {
	hxassertf(m_file_pimpl_ != 0, "bad_file");
	return reinterpret_cast<const hxesp_boot_open_file*>(m_file_pimpl_)->position;
}

bool hxfile::set_pos(size_t position) {
	hxassertf(m_file_pimpl_ != 0, "bad_file");
	hxesp_boot_open_file& file = *reinterpret_cast<hxesp_boot_open_file*>(m_file_pimpl_);
	hxassertf(position <= file.size || (m_open_mode_ & hxfile::open_mode_asserts) == 0u,
		"bad_seek %zu size %zu", position, file.size);
	m_fail_ = position > file.size;
	if(!m_fail_) {
		file.position = position;
		m_eof_ = false;
	}
	return !m_fail_;
}

// Requests stop at the end of the file, so the end costs no request.
size_t hxfile::read(void* bytes, size_t buffer_size, size_t byte_count) {
	hxassertf(((m_open_mode_ & hxfile::open_mode_in) != 0u) && (m_file_pimpl_ != 0), "bad_file");
	hxassert_hard(byte_count <= buffer_size || ((m_open_mode_ & hxfile::open_mode_asserts) == 0u),
		"read want %zu cap %zu", byte_count, buffer_size);

	if(byte_count > buffer_size) {
		m_fail_ = true;
		return 0u;
	}

	hxesp_boot_open_file& file = *reinterpret_cast<hxesp_boot_open_file*>(m_file_pimpl_);
	uint8_t* const dst = static_cast<uint8_t*>(bytes);
	const size_t wanted = hxmin(byte_count, file.size - file.position);
	size_t total = 0u;
	while(total < wanted) {
		const size_t count = hxmin<size_t>(wanted - total, HXESP_BOOT_LINK_CHUNK);
		const size_t reply_size = hxesp_boot_link_call(dst + total, count, "read %s %zx %zx",
			file.name, file.position, count).value_or(0u);
		total += reply_size;
		file.position += reply_size;
		if(reply_size != count) {
			break;
		}
	}

	hxassertf((total == byte_count) || ((m_open_mode_ & hxfile::open_mode_asserts) == 0u),
		"hxlink read %s want %zu got %zu", file.name, byte_count, total);

	if(total != byte_count) {
		m_fail_ = true;
		m_eof_ = (file.position == file.size);
	}
	return total;
}

size_t hxfile::write(const void* bytes, size_t byte_count) {
	hxassertf((m_open_mode_ & hxfile::open_mode_out) != 0u, "bad_file");

	if(m_file_pimpl_ == 0) {
		return byte_count;
	}
	hxesp_boot_port_write(bytes, byte_count);

	// hxout and hxerr are shared by concurrent logging. Only a change is stored.
	if(m_fail_) {
		m_fail_ = false;
	}
	return byte_count;
}

bool hxfile::flush(void) { // NOLINT(readability-make-member-function-const)
	hxassertf((m_open_mode_ & hxfile::open_mode_out) != 0u, "bad_file");
	if(m_file_pimpl_ != 0) {
		hxesp_boot_port_flush();
	}
	return true;
}

// One write keeps a line whole.
bool hxfile::print(const char* format, ...) {
	hxassertf((m_open_mode_ & hxfile::open_mode_out) != 0u, "bad_file");

	if(m_file_pimpl_ == 0) {
		return true;
	}

	hxarray<char, HX_MAX_LINE> line;
	va_list args; // NOLINT(cppcoreguidelines-init-variables)
	va_start(args, format);
	const int len = ::vsnprintf(line.data(), static_cast<size_t>(line.size_bytes()), format, args);
	va_end(args);

	hxassert_hard(len >= 0 || ((m_open_mode_ & hxfile::open_mode_asserts) == 0u),
		"vsnprintf %d", len);
	if(len < 0) {
		m_fail_ = true;
		return false;
	}
	hxesp_boot_port_write(line.data(), static_cast<size_t>(hxmin<hxsize_t>(len, line.size() - 1)));
	return true;
}

HX_NS_END_
//#endif // (HX_USE_FILE_IO) == 3
