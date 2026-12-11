// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include "hxesp_worm_store.hpp"

#include "hxesp_sdk_card.hpp"

#include <errno.h>
#include <string.h>
#include <unistd.h>

namespace {

constexpr char c_record_tag[] = "hxesp_worm 2 ";
constexpr char c_manifest_tag[] = "hxesp_worm manifest 1 ";
constexpr uint32_t c_record_index_max = 99999999u;
constexpr uint32_t c_records_per_folder = 1000u;
static_assert(sizeof c_manifest_tag - 1u + 20u + 1u + 64u + 1u
	== c_hxesp_worm_store_manifest_line_max);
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

// Writes `value` as `count` decimal digits with leading zeros.
void decimal_digits(uint32_t value, char* digits, size_t count) {
	for(size_t digit_index = count; digit_index != 0u; --digit_index) {
		digits[digit_index - 1u] = static_cast<char>('0' + value % 10u);
		value /= 10u;
	}
}

// The longest path the store makes, "YYYYMM/" and an upload's name, or
// "+BBBBB/" and a record's name, with its NUL.
constexpr size_t c_path_size = 7u + c_hxesp_worm_store_name_length + 1u;
static_assert(c_path_size - 1u <= HXESP_SDK_CARD_NAME_MAX);

// Writes record `index`'s name, "+" and 8 digits.
void record_name(uint32_t index, char (&name)[c_hxesp_worm_store_record_name_size]) {
	name[0] = '+';
	decimal_digits(index, name + 1, 8u);
	name[9] = '\0';
}

// Writes record `index`'s path, its folder "+" and index / 1000 as 5 digits, a
// '/' and its name. With `folder_only` it stops before the '/'.
void record_path(uint32_t index, char (&path)[c_path_size], bool folder_only=false) {
	path[0] = '+';
	decimal_digits(index / c_records_per_folder, path + 1, 5u);
	if(folder_only) {
		path[6] = '\0';
		return;
	}
	path[6] = '/';
	char name[c_hxesp_worm_store_record_name_size];
	record_name(index, name);
	::memcpy(path + 7, name, sizeof name);
}

// Writes the folder of uploads made at Unix time `time`, its year and month in
// UTC as YYYYMM. With `name` it adds a '/' and the name.
void upload_path(uint32_t time, const char* name, char (&path)[c_path_size]) {
	// Howard Hinnant's civil_from_days for days since 1970-01-01, which are
	// never negative here.
	const uint32_t shifted_days = time / 86400u + 719468u;
	const uint32_t era = shifted_days / 146097u;
	const uint32_t day_of_era = shifted_days - era * 146097u;
	const uint32_t year_of_era
		= (day_of_era - day_of_era / 1460u + day_of_era / 36524u - day_of_era / 146096u) / 365u;
	const uint32_t day_of_year = day_of_era - (365u * year_of_era + year_of_era / 4u
		- year_of_era / 100u);
	const uint32_t shifted_month = (5u * day_of_year + 2u) / 153u;
	const uint32_t month = shifted_month < 10u ? shifted_month + 3u : shifted_month - 9u;
	const uint32_t year = year_of_era + era * 400u + (month <= 2u ? 1u : 0u);
	decimal_digits(year, path, 4u);
	decimal_digits(month, path + 4, 2u);
	if(name == hxnull) {
		path[6] = '\0';
		return;
	}
	path[6] = '/';
	::memcpy(path + 7, name, c_hxesp_worm_store_name_length + 1u);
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
	char path[c_path_size];
	record_path(index, path);
	const int descriptor = hxesp_sdk_card_open(path);
	if(descriptor < 0) {
		return errno != ENOENT;
	}
	::close(descriptor);
	return true;
}

// Parses a manifest's first line, "hxesp_worm manifest 1 <size> <sha256>\n",
// from the `size` bytes at `bytes`, which may go on past it.
bool manifest_line_parse(const char* bytes, size_t size, uint64_t& archive_size,
		hxesp_worm_sha256_digest& archive_hash) {
	const size_t tag_size = sizeof c_manifest_tag - 1u;
	const char* const line_end = static_cast<const char*>(::memchr(bytes, '\n', size));
	if(line_end == hxnull || size < tag_size || ::memcmp(bytes, c_manifest_tag, tag_size) != 0) {
		return false;
	}
	const char* const size_field = bytes + tag_size;
	const char* const size_end = field_end(size_field, line_end);
	return line_end - size_end == 1 + c_hex_size
		&& parse_decimal(size_field, static_cast<size_t>(size_end - size_field), archive_size)
		&& parse_hex(size_end + 1, archive_hash);
}

// Makes folder `path` if it is not there.
bool folder_make(const char* path) {
	return hxesp_sdk_card_mkdir(path) == 0 || errno == EEXIST;
}

bool digest_equal(const hxesp_worm_sha256_digest& left, const hxesp_worm_sha256_digest& right) {
	return ::memcmp(left.data(), right.data(), static_cast<size_t>(left.size_bytes())) == 0;
}

// Writes the path of the manifest of time `time`.
void manifest_path(uint32_t time, char (&path)[c_path_size]) {
	char name[c_hxesp_worm_store_name_length + 1];
	for(size_t digit_index = 0u; digit_index < 8u; ++digit_index) {
		name[digit_index] = "0123456789ABCDEF"[(time >> (28u - digit_index * 4u)) & 0xfu];
	}
	::memcpy(name + 8, ".MAN", 5u);
	upload_path(time, name, path);
}

// Reads the archive's size and SHA-256 from the first line of the manifest of
// time `time`.
bool manifest_line_read(uint32_t time, uint64_t& archive_size,
		hxesp_worm_sha256_digest& archive_hash) {
	char path[c_path_size];
	manifest_path(time, path);
	const int descriptor = hxesp_sdk_card_open(path);
	if(descriptor < 0) {
		return false;
	}
	char line[c_hxesp_worm_store_manifest_line_max];
	const ssize_t line_size = read_full(descriptor, line, sizeof line);
	::close(descriptor);
	return line_size > 0
		&& manifest_line_parse(line, static_cast<size_t>(line_size), archive_size, archive_hash);
}

bool upload_exists(uint32_t time, const char* name) {
	char path[c_path_size];
	upload_path(time, name, path);
	const int descriptor = hxesp_sdk_card_open(path);
	if(descriptor < 0) {
		return false;
	}
	::close(descriptor);
	return true;
}

// The fields of a record.
class record_fields {
public:
	record_fields(void) : hash(0u), chain(0u) { }
	char name[c_hxesp_worm_store_name_length + 1] = { };
	uint32_t time = 0u;
	hxesp_worm_store_kind kind = hxesp_worm_store_kind::manifest;
	uint64_t size = 0u;
	hxesp_worm_sha256_digest hash;
	hxesp_worm_sha256_digest chain;
};

// Reads and parses record `index`. With `previous_chain` the record also has
// to rebuild from it byte for byte, chain included.
bool record_read(uint32_t index, const hxesp_worm_sha256_digest* previous_chain,
		record_fields& fields) {
	char path[c_path_size];
	record_path(index, path);
	const int descriptor = hxesp_sdk_card_open(path);
	if(descriptor < 0) {
		return false;
	}
	// One byte more than a record may have.
	char record[c_hxesp_worm_store_record_max + 1];
	const ssize_t read_size = read_full(descriptor, record, sizeof record);
	::close(descriptor);
	if(read_size < 0) {
		return false;
	}
	const size_t record_size = static_cast<size_t>(read_size);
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
	if(name_end - name_field != c_hxesp_worm_store_name_length) {
		return false;
	}
	const char* const size_field = name_end + 1;
	const char* const size_end = field_end(size_field, line_end);
	if(line_end - size_end != 1 + c_hex_size + 1 + c_hex_size) {
		return false;
	}
	const char* const hash_field = size_end + 1;
	::memcpy(fields.name, name_field, static_cast<size_t>(c_hxesp_worm_store_name_length));
	fields.name[c_hxesp_worm_store_name_length] = '\0';
	uint64_t parsed_index = 0u;
	if(!parse_decimal(index_field, static_cast<size_t>(index_end - index_field), parsed_index)
			|| parsed_index != index
			|| !hxesp_worm_store::name_parse(fields.name, fields.time, fields.kind)
			|| !parse_decimal(size_field, static_cast<size_t>(size_end - size_field), fields.size)
			|| !parse_hex(hash_field, fields.hash) || hash_field[c_hex_size] != ' '
			|| !parse_hex(hash_field + c_hex_size + 1, fields.chain)) {
		return false;
	}
	if(previous_chain == hxnull) {
		return true;
	}
	hxesp_worm_record_text expected_record;
	hxesp_worm_sha256_digest chain;
	return record_build(expected_record, index, fields.name, fields.size, fields.hash,
			*previous_chain, chain)
		&& expected_record.size() == record_size
		&& ::memcmp(expected_record.data(), record, record_size) == 0;
}

} // namespace

bool hxesp_worm_store::name_parse(const char* name, uint32_t& time,
		hxesp_worm_store_kind& kind) {
	if(name == hxnull) {
		return false;
	}
	uint32_t parsed_time = 0u;
	for(size_t digit_index = 0u; digit_index < 8u; ++digit_index) {
		const char digit = name[digit_index];
		uint32_t nibble = 0u;
		// Uppercase only. FAT folds case, so one spelling per file.
		if(digit >= '0' && digit <= '9') {
			nibble = static_cast<uint32_t>(digit - '0');
		}
		else if(digit >= 'A' && digit <= 'F') {
			nibble = static_cast<uint32_t>(digit - 'A' + 10);
		}
		else {
			return false;
		}
		parsed_time = (parsed_time << 4) | nibble;
	}
	if(::strcmp(name + 8, ".MAN") == 0) {
		kind = hxesp_worm_store_kind::manifest;
	}
	else if(::strcmp(name + 8, ".TXZ") == 0) {
		kind = hxesp_worm_store_kind::archive;
	}
	else {
		return false;
	}
	time = parsed_time;
	return true;
}

bool hxesp_worm_store::start(void) {
	m_writable_ = false;
	m_next_index_ = 1u;
	m_any_upload_ = false;
	m_last_time_ = 0u;
	m_archive_expected_ = false;
	::memset(m_chain_.data(), 0, static_cast<size_t>(m_chain_.size_bytes()));
	m_writable_ = start_();
	publish_();
	return m_writable_;
}

bool hxesp_worm_store::start_(void) {
	// Finds the last record by search, from the records that exist. Each probe
	// is an open by name, which FatFs finds by reading its folder from the
	// start, so the whole chain is left to hxesp_worm_verify.py.
	if(!record_exists(1u)) {
		// A deleted first record leaves a gap.
		return !record_exists(2u);
	}
	uint32_t found_index = 1u;
	uint32_t missing_index = 2u;
	while(record_exists(missing_index)) {
		found_index = missing_index;
		if(missing_index > c_record_index_max / 2u) {
			missing_index = c_record_index_max + 1u;
			break;
		}
		missing_index *= 2u;
	}
	while(missing_index - found_index > 1u) {
		const uint32_t middle_index = found_index + (missing_index - found_index) / 2u;
		if(record_exists(middle_index)) {
			found_index = middle_index;
		}
		else {
			missing_index = middle_index;
		}
	}
	const uint32_t last_index = found_index;
	// A record past the one after the last means one was deleted, or the
	// search went wrong around a gap.
	if(last_index < c_record_index_max - 1u && record_exists(last_index + 2u)) {
		return false;
	}

	// The last record has to rebuild from the chain of the one before it, and
	// to be in order after it.
	record_fields previous_fields;
	if(last_index > 1u && !record_read(last_index - 1u, hxnull, previous_fields)) {
		return false;
	}
	record_fields last_fields;
	if(!record_read(last_index, last_index > 1u ? &previous_fields.chain : &m_chain_,
			last_fields)) {
		return false;
	}
	if(last_fields.kind == hxesp_worm_store_kind::manifest) {
		if(last_index > 1u && last_fields.time <= previous_fields.time) {
			return false;
		}
		// The archive that may follow is checked against this manifest's first
		// line, so its bytes have to be those of its record.
		m_last_time_ = last_fields.time;
		m_manifest_size_ = last_fields.size;
		m_manifest_hash_ = last_fields.hash;
		if(last_fields.size > HXESP_WORM_STORE_MANIFEST_MAX || !manifest_hash_()) {
			return false;
		}
		m_archive_expected_ = true;
	}
	else {
		uint64_t archive_size = 0u;
		hxesp_worm_sha256_digest archive_hash;
		if(last_index == 1u || previous_fields.kind != hxesp_worm_store_kind::manifest
				|| previous_fields.time != last_fields.time
				|| !manifest_line_read(last_fields.time, archive_size, archive_hash)
				|| archive_size != last_fields.size
				|| !digest_equal(archive_hash, last_fields.hash)
				|| !upload_exists(last_fields.time, last_fields.name)) {
			return false;
		}
		m_last_time_ = last_fields.time;
	}
	m_any_upload_ = true;
	m_chain_ = last_fields.chain;
	m_next_index_ = last_index + 1u;
	return true;
}

// Hashes the last manifest, at m_last_time_, which has to match its record, and
// reads the archive's size and SHA-256 from its first line.
bool hxesp_worm_store::manifest_hash_(void) {
	char path[c_path_size];
	manifest_path(m_last_time_, path);
	const int descriptor = hxesp_sdk_card_open(path);
	if(descriptor < 0) {
		return false;
	}
	hxesp_worm_sha256 manifest_hash;
	uint64_t manifest_size = 0u;
	char line[c_hxesp_worm_store_manifest_line_max];
	size_t line_size = 0u;
	uint8_t block[512];
	ssize_t block_size = 0;
	while((block_size = read_full(descriptor, block, sizeof block)) > 0) {
		manifest_hash.add(block, static_cast<size_t>(block_size));
		const size_t line_part = static_cast<size_t>(block_size) < sizeof line - line_size
			? static_cast<size_t>(block_size) : sizeof line - line_size;
		::memcpy(line + line_size, block, line_part);
		line_size += line_part;
		manifest_size += static_cast<uint64_t>(block_size);
		if(static_cast<size_t>(block_size) < sizeof block) {
			break;
		}
	}
	::close(descriptor);
	hxesp_worm_sha256_digest digest;
	manifest_hash.finish(digest);
	return block_size >= 0 && manifest_size == m_manifest_size_
		&& digest_equal(digest, m_manifest_hash_)
		&& manifest_line_parse(line, line_size, m_file_size_expected_, m_file_hash_expected_);
}

bool hxesp_worm_store::open_read(const char* name) {
	if(m_descriptor_ >= 0) {
		return false;
	}
	char path[c_path_size];
	uint32_t time = 0u;
	hxesp_worm_store_kind kind = hxesp_worm_store_kind::manifest;
	if(name_parse(name, time, kind)) {
		upload_path(time, name, path);
	}
	else {
		// A record's name, "+" and 8 decimal digits.
		if(name == hxnull || name[0] != '+' || ::strlen(name) != 9u) {
			return false;
		}
		uint32_t index = 0u;
		for(size_t digit_index = 1u; digit_index < 9u; ++digit_index) {
			if(name[digit_index] < '0' || name[digit_index] > '9') {
				return false;
			}
			index = index * 10u + static_cast<uint32_t>(name[digit_index] - '0');
		}
		if(index == 0u) {
			return false;
		}
		record_path(index, path);
	}
	m_descriptor_ = hxesp_sdk_card_open(path);
	m_writing_ = false;
	return m_descriptor_ >= 0;
}

bool hxesp_worm_store::open_write(const char* name) {
	uint32_t time = 0u;
	hxesp_worm_store_kind kind = hxesp_worm_store_kind::manifest;
	if(m_descriptor_ >= 0 || !m_writable_ || !name_parse(name, time, kind)) {
		return false;
	}
	uint64_t kind_limit = 0u;
	if(kind == hxesp_worm_store_kind::manifest) {
		if(m_any_upload_ && time <= m_last_time_) {
			return false;
		}
		kind_limit = HXESP_WORM_STORE_MANIFEST_MAX;
	}
	else {
		if(!m_archive_expected_ || time != m_last_time_) {
			return false;
		}
		kind_limit = m_file_size_expected_;
	}
	uint64_t free_bytes = 0u;
	if(!hxesp_sdk_card_free(&free_bytes) || free_bytes <= m_reserve_bytes_) {
		return false;
	}
	char path[c_path_size];
	upload_path(time, hxnull, path);
	if(!folder_make(path)) {
		return false;
	}
	upload_path(time, name, path);
	// O_EXCL is the check. A name that exists is refused before any byte of it
	// can change.
	m_descriptor_ = hxesp_sdk_card_create(path);
	if(m_descriptor_ < 0) {
		return false;
	}
	m_writing_ = true;
	m_write_failed_ = false;
	::memcpy(m_name_.data(), name, c_hxesp_worm_store_name_length + 1u);
	m_kind_ = kind;
	m_time_ = time;
	m_size_ = 0u;
	m_size_limit_ = free_bytes - m_reserve_bytes_;
	if(m_size_limit_ > kind_limit) {
		m_size_limit_ = kind_limit;
	}
	m_file_hash_.reset();
	m_manifest_line_size_ = 0;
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
	if(m_kind_ == hxesp_worm_store_kind::manifest) {
		const size_t line_room
			= static_cast<size_t>(m_manifest_line_.size() - m_manifest_line_size_);
		const size_t line_part = size < line_room ? size : line_room;
		::memcpy(m_manifest_line_.data() + m_manifest_line_size_, bytes, line_part);
		m_manifest_line_size_ += static_cast<hxsize_t>(line_part);
	}
	return true;
}

bool hxesp_worm_store::end_(void) {
	if(m_descriptor_ < 0) {
		return false;
	}
	// FatFs writes the directory entry and the last data when it closes.
	const bool closed = ::close(m_descriptor_) == 0;
	m_descriptor_ = -1;
	m_writing_ = false;
	publish_();
	return closed;
}

bool hxesp_worm_store::finish(void) {
	const bool writing = m_writing_;
	if(!end_() || !writing || m_write_failed_) {
		return false;
	}
	hxesp_worm_sha256_digest file_hash;
	m_file_hash_.finish(file_hash);
	uint64_t archive_size = 0u;
	hxesp_worm_sha256_digest archive_hash;
	const bool upload_valid = m_kind_ == hxesp_worm_store_kind::manifest
		? manifest_line_parse(m_manifest_line_.data(), static_cast<size_t>(m_manifest_line_size_),
			archive_size, archive_hash)
		: m_size_ == m_file_size_expected_ && digest_equal(file_hash, m_file_hash_expected_);
	if(!upload_valid) {
		return false;
	}
	if(!commit_(file_hash)) {
		// The next record's number is in doubt.
		m_writable_ = false;
		publish_();
		return false;
	}
	m_any_upload_ = true;
	m_last_time_ = m_time_;
	m_archive_expected_ = m_kind_ == hxesp_worm_store_kind::manifest;
	if(m_archive_expected_) {
		m_file_size_expected_ = archive_size;
		m_file_hash_expected_ = archive_hash;
		m_manifest_size_ = m_size_;
		m_manifest_hash_ = file_hash;
	}
	publish_();
	return true;
}

bool hxesp_worm_store::commit_(const hxesp_worm_sha256_digest& file_hash) {
	hxesp_worm_record_text record;
	hxesp_worm_sha256_digest chain;
	if(m_next_index_ > c_record_index_max
			|| !record_build(record, m_next_index_, m_name_.data(), m_size_, file_hash, m_chain_,
				chain)) {
		return false;
	}
	char path[c_path_size];
	record_path(m_next_index_, path, true);
	if(!folder_make(path)) {
		return false;
	}
	record_path(m_next_index_, path);
	const int descriptor = hxesp_sdk_card_create(path);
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
