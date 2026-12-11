// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include "hxesp_worm_store.hpp"

#include "hxesp_sdk_card.hpp"

#include <errno.h>
#include <string.h>
#include <unistd.h>

static_assert(HXESP_WORM_STORE_NAME_MAX < HXESP_SDK_CARD_NAME_MAX);

namespace {

constexpr char c_record_tag[] = "hxesp_worm 1 ";
constexpr uint32_t c_record_index_max = 99999999u;
constexpr hxsize_t c_hex_size = c_hxesp_worm_sha256_size * 2;

// A line of text built in place. Fails instead of overrunning.
class hxesp_worm_record_text {
public:
	bool add(const char* text) {
		const size_t text_size = ::strlen(text);
		if(text_size > static_cast<size_t>(c_hxesp_worm_store_record_max) - m_size_) {
			return false;
		}
		::memcpy(m_bytes_.data() + m_size_, text, text_size);
		m_size_ += text_size;
		return true;
	}

	bool add_decimal(uint64_t value) {
		char digits[21];
		size_t digit_index = sizeof digits - 1u;
		digits[digit_index] = '\0';
		do {
			digits[--digit_index] = static_cast<char>('0' + value % 10u);
			value /= 10u;
		} while(value != 0u);
		return add(digits + digit_index);
	}

	bool add_hex(const hxesp_worm_sha256_digest& digest) {
		constexpr char c_hex_digits[] = "0123456789abcdef";
		char hex_text[c_hex_size + 1];
		for(hxsize_t byte_index = 0; byte_index < c_hxesp_worm_sha256_size; ++byte_index) {
			hex_text[byte_index * 2] = c_hex_digits[digest[byte_index] >> 4];
			hex_text[byte_index * 2 + 1] = c_hex_digits[digest[byte_index] & 0xfu];
		}
		hex_text[c_hex_size] = '\0';
		return add(hex_text);
	}

	const char* data(void) const { return m_bytes_.data(); }
	size_t size(void) const { return m_size_; }

private:
	hxarray<char, c_hxesp_worm_store_record_max> m_bytes_;
	size_t m_size_ = 0u;
};

// Writes record `index`'s name, "+" and 8 digits.
void record_name(uint32_t index, char (&name)[c_hxesp_worm_store_record_name_size]) {
	name[0] = '+';
	for(size_t digit_index = 8u; digit_index != 0u; --digit_index) {
		name[digit_index] = static_cast<char>('0' + index % 10u);
		index /= 10u;
	}
	name[9] = '\0';
}

// Builds a record's line and returns its chain.
bool record_build(hxesp_worm_record_text& record, uint32_t index, const char* name, uint64_t size,
		const hxesp_worm_sha256_digest& file_hash, const hxesp_worm_sha256_digest& previous_chain,
		hxesp_worm_sha256_digest& chain) {
	if(!(record.add(c_record_tag) && record.add_decimal(index) && record.add(" ")
			&& record.add(name) && record.add(" ") && record.add_decimal(size) && record.add(" ")
			&& record.add_hex(file_hash))) {
		return false;
	}
	hxesp_worm_sha256 chain_hash;
	chain_hash.add(previous_chain.data(), static_cast<size_t>(previous_chain.size_bytes()));
	chain_hash.add(record.data(), record.size());
	chain_hash.finish(chain);
	return record.add(" ") && record.add_hex(chain) && record.add("\n");
}

// Reads up to `size` bytes, fewer only at the end. Returns the count or -1.
ssize_t read_full(int descriptor, void* bytes, size_t size) {
	size_t total_size = 0u;
	while(total_size < size) {
		const ssize_t part_size = ::read(descriptor, static_cast<uint8_t*>(bytes) + total_size,
			size - total_size);
		if(part_size < 0) {
			return -1;
		}
		if(part_size == 0) {
			break;
		}
		total_size += static_cast<size_t>(part_size);
	}
	return static_cast<ssize_t>(total_size);
}

// Parses `count` decimal digits without a leading zero. Fails on overflow.
bool parse_decimal(const char* digits, size_t count, uint64_t& value) {
	if(count == 0u || count > 20u || (count > 1u && digits[0] == '0')) {
		return false;
	}
	value = 0u;
	for(size_t digit_index = 0u; digit_index < count; ++digit_index) {
		const char digit = digits[digit_index];
		if(digit < '0' || digit > '9'
				|| value > (UINT64_MAX - static_cast<uint64_t>(digit - '0')) / 10u) {
			return false;
		}
		value = value * 10u + static_cast<uint64_t>(digit - '0');
	}
	return true;
}

bool parse_hex(const char* hex_text, hxesp_worm_sha256_digest& digest) {
	for(hxsize_t byte_index = 0; byte_index < c_hxesp_worm_sha256_size; ++byte_index) {
		uint8_t byte_value = 0u;
		for(hxsize_t nibble_index = 0; nibble_index < 2; ++nibble_index) {
			const char digit = hex_text[byte_index * 2 + nibble_index];
			uint8_t nibble = 0u;
			if(digit >= '0' && digit <= '9') {
				nibble = static_cast<uint8_t>(digit - '0');
			}
			else if(digit >= 'a' && digit <= 'f') {
				nibble = static_cast<uint8_t>(digit - 'a' + 10);
			}
			else {
				return false;
			}
			byte_value = static_cast<uint8_t>((byte_value << 4) | nibble);
		}
		digest[byte_index] = byte_value;
	}
	return true;
}

// Returns the end of the field at `field`, a space or the end of the line.
const char* field_end(const char* field, const char* line_end) {
	const char* end = field;
	while(end != line_end && *end != ' ') {
		++end;
	}
	return end;
}

// Returns whether record `index` can be opened. Fails safe: an error other than
// ENOENT counts as there.
bool record_exists(uint32_t index) {
	char name[c_hxesp_worm_store_record_name_size];
	record_name(index, name);
	const int descriptor = hxesp_sdk_card_open(name);
	if(descriptor < 0) {
		return errno != ENOENT;
	}
	::close(descriptor);
	return true;
}

} // namespace

bool hxesp_worm_store::user_name_valid(const char* name) {
	if(!hxesp_sdk_card_name_valid(name)) {
		return false;
	}
	const size_t name_length = ::strlen(name);
	const char first = name[0];
	const bool first_valid = (first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z')
		|| (first >= '0' && first <= '9');
	// FAT drops a trailing '.', which would let two names reach one file.
	return first_valid && name_length <= HXESP_WORM_STORE_NAME_MAX
		&& name[name_length - 1u] != '.' && ::strchr(name, '+') == hxnull;
}

bool hxesp_worm_store::start(void) {
	m_writable_ = false;
	m_next_index_ = 1u;
	::memset(m_chain_.data(), 0, static_cast<size_t>(m_chain_.size_bytes()));
	for(;;) {
		char name[c_hxesp_worm_store_record_name_size];
		record_name(m_next_index_, name);
		const int descriptor = hxesp_sdk_card_open(name);
		if(descriptor < 0) {
			// The first missing record ends them, unless the one after it is
			// there, which means a record was deleted. Any other failure is a
			// fault. A deleted last record is not seen here. A host that keeps
			// the chain sees it.
			m_writable_ = errno == ENOENT && !record_exists(m_next_index_ + 1u);
			break;
		}
		// One byte more than a record may have.
		char record[c_hxesp_worm_store_record_max + 1];
		const ssize_t record_size = read_full(descriptor, record, sizeof record);
		::close(descriptor);
		if(record_size < 0 || !record_check_(m_next_index_, record,
				static_cast<size_t>(record_size))) {
			break;
		}
		if(m_next_index_ == c_record_index_max) {
			break;
		}
		++m_next_index_;
	}
	publish_();
	return m_writable_;
}

bool hxesp_worm_store::record_check_(uint32_t index, const char* record, size_t record_size) {
	// Parses the fields that the record commits to and then builds the record
	// again, which has to match byte for byte.
	const size_t tag_size = sizeof c_record_tag - 1u;
	if(record_size > static_cast<size_t>(c_hxesp_worm_store_record_max) || record_size < tag_size
			|| record[record_size - 1u] != '\n' || ::memcmp(record, c_record_tag, tag_size) != 0) {
		return false;
	}
	const char* const line_end = record + record_size - 1u;
	const char* const index_field = record + tag_size;
	const char* const index_end = field_end(index_field, line_end);
	if(index_end == line_end) {
		return false;
	}
	const char* const name_field = index_end + 1;
	const char* const name_end = field_end(name_field, line_end);
	if(name_end == line_end || name_end - name_field > HXESP_WORM_STORE_NAME_MAX) {
		return false;
	}
	const char* const size_field = name_end + 1;
	const char* const size_end = field_end(size_field, line_end);
	if(line_end - size_end != 1 + c_hex_size + 1 + c_hex_size) {
		return false;
	}
	const char* const hash_field = size_end + 1;

	char name[HXESP_WORM_STORE_NAME_MAX + 1];
	::memcpy(name, name_field, static_cast<size_t>(name_end - name_field));
	name[name_end - name_field] = '\0';
	uint64_t parsed_index = 0u;
	uint64_t file_size = 0u;
	hxesp_worm_sha256_digest file_hash;
	if(!parse_decimal(index_field, static_cast<size_t>(index_end - index_field), parsed_index)
			|| parsed_index != index || !user_name_valid(name)
			|| !parse_decimal(size_field, static_cast<size_t>(size_end - size_field), file_size)
			|| !parse_hex(hash_field, file_hash)) {
		return false;
	}

	hxesp_worm_record_text expected_record;
	hxesp_worm_sha256_digest chain;
	if(!record_build(expected_record, index, name, file_size, file_hash, m_chain_, chain)
			|| expected_record.size() != record_size
			|| ::memcmp(expected_record.data(), record, record_size) != 0) {
		return false;
	}

	// The file has to be there. Its bytes are left to hxesp_worm_verify.py.
	const int descriptor = hxesp_sdk_card_open(name);
	if(descriptor < 0) {
		return false;
	}
	::close(descriptor);
	m_chain_ = chain;
	return true;
}

bool hxesp_worm_store::open_read(const char* name) {
	if(m_descriptor_ >= 0) {
		return false;
	}
	m_descriptor_ = hxesp_sdk_card_open(name);
	m_writing_ = false;
	return m_descriptor_ >= 0;
}

bool hxesp_worm_store::open_write(const char* name) {
	if(m_descriptor_ >= 0 || !m_writable_ || !user_name_valid(name)) {
		return false;
	}
	uint64_t free_bytes = 0u;
	if(!hxesp_sdk_card_free(&free_bytes) || free_bytes <= m_reserve_bytes_) {
		return false;
	}
	// O_EXCL is the check. A name that exists is refused before any byte of it
	// can change.
	m_descriptor_ = hxesp_sdk_card_create(name);
	if(m_descriptor_ < 0) {
		return false;
	}
	m_writing_ = true;
	m_write_failed_ = false;
	::strcpy(m_name_.data(), name);
	m_size_ = 0u;
	m_size_limit_ = free_bytes - m_reserve_bytes_;
	m_file_hash_.reset();
	return true;
}

int hxesp_worm_store::read(void* bytes, size_t size) {
	if(m_descriptor_ < 0 || m_writing_) {
		return -1;
	}
	return static_cast<int>(read_full(m_descriptor_, bytes, size));
}

bool hxesp_worm_store::write(const void* bytes, size_t size) {
	if(m_descriptor_ < 0 || !m_writing_ || m_write_failed_) {
		return false;
	}
	// A failed write is never committed, because the bytes on the card are not
	// the bytes hashed.
	if(size > m_size_limit_ - m_size_) {
		m_write_failed_ = true;
		return false;
	}
	size_t written_size = 0u;
	while(written_size < size) {
		const ssize_t part_size = ::write(m_descriptor_,
			static_cast<const uint8_t*>(bytes) + written_size, size - written_size);
		if(part_size <= 0) {
			m_write_failed_ = true;
			return false;
		}
		written_size += static_cast<size_t>(part_size);
	}
	m_file_hash_.add(bytes, size);
	m_size_ += size;
	return true;
}

void hxesp_worm_store::close(bool complete) {
	if(m_descriptor_ < 0) {
		return;
	}
	// FatFs writes the directory entry and the last data when it closes.
	const bool closed = ::close(m_descriptor_) == 0;
	m_descriptor_ = -1;
	if(m_writing_ && complete && closed && !m_write_failed_ && !commit_()) {
		// The next record's number is in doubt.
		m_writable_ = false;
	}
	m_writing_ = false;
	publish_();
}

bool hxesp_worm_store::commit_(void) {
	hxesp_worm_sha256_digest file_hash;
	m_file_hash_.finish(file_hash);
	hxesp_worm_record_text record;
	hxesp_worm_sha256_digest chain;
	if(m_next_index_ > c_record_index_max
			|| !record_build(record, m_next_index_, m_name_.data(), m_size_, file_hash, m_chain_,
				chain)) {
		return false;
	}
	char name[c_hxesp_worm_store_record_name_size];
	record_name(m_next_index_, name);
	const int descriptor = hxesp_sdk_card_create(name);
	if(descriptor < 0) {
		return false;
	}
	const bool written = ::write(descriptor, record.data(), record.size())
		== static_cast<ssize_t>(record.size());
	if(::close(descriptor) != 0 || !written) {
		return false;
	}
	m_chain_ = chain;
	++m_next_index_;
	return true;
}

void hxesp_worm_store::publish_(void) {
	const uint32_t chain_prefix = (static_cast<uint32_t>(m_chain_[0]) << 24)
		| (static_cast<uint32_t>(m_chain_[1]) << 16) | (static_cast<uint32_t>(m_chain_[2]) << 8)
		| m_chain_[3];
	__atomic_store_n(&m_shown_record_count_, m_next_index_ - 1u, __ATOMIC_RELAXED);
	__atomic_store_n(&m_shown_chain_prefix_, chain_prefix, __ATOMIC_RELAXED);
	__atomic_store_n(&m_shown_writable_, m_writable_ ? 1u : 0u, __ATOMIC_RELAXED);
}

hxesp_worm_store_summary hxesp_worm_store::summary(void) const {
	hxesp_worm_store_summary store_summary;
	store_summary.record_count = __atomic_load_n(&m_shown_record_count_, __ATOMIC_RELAXED);
	store_summary.chain_prefix = __atomic_load_n(&m_shown_chain_prefix_, __ATOMIC_RELAXED);
	store_summary.writable = __atomic_load_n(&m_shown_writable_, __ATOMIC_RELAXED) != 0u;
	return store_summary;
}
