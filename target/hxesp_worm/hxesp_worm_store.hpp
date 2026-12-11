#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The files on the card, each written once and read many times. Level 1.
//
// The store only creates files and reads them, through hxesp_sdk_card.hpp. It
// never deletes, renames, truncates, appends to or rewrites a file, and nothing
// it links can. A write that does not finish leaves its partial file under its
// name, which is then taken.
//
// A finished write is committed by creating a commit record, which is a new
// file too. Record n is named "+" and n as 8 decimal digits, from +00000001.
// It is one line of text:
//
//   hxesp_worm 1 <n> <name> <size> <sha256> <chain>
//
// where <sha256> is the SHA-256 of the file's bytes and <chain> is the SHA-256
// of the 32 bytes of the previous record's chain, or 32 zero bytes for record 1,
// followed by the record's text up to <chain> without its space. Both are 64
// lowercase hexadecimal digits. The chain of the last record commits to every
// record before it. A host that keeps an earlier chain value can show that no
// record before it was changed, and can check each file against its record.
//
// At start the store checks every record's chain and that its file opens. Any
// fault and the store takes no writes until the card is looked at on a PC.
// Reads still work. Files are not hashed at start, which would take minutes on
// a large card. hxesp_worm_verify.py checks them.
//
// A user file name is 1 to HXESP_WORM_STORE_NAME_MAX of A-Z, a-z, 0-9, '.',
// '_' and '-', starts with a letter or digit and does not end with '.'. A
// record's name starts with '+', so no user file takes it. Either may be read.

#include "hxesp_worm_sha256.hpp"

#if !defined HXESP_WORM_STORE_NAME_MAX
// lwIP's TFTP_MAX_FILENAME_LEN.
#define HXESP_WORM_STORE_NAME_MAX 20
#endif

#if !defined HXESP_WORM_STORE_RESERVE_BYTES
// The free space a write may not use. It keeps room for the commit records of
// files written up to it.
#define HXESP_WORM_STORE_RESERVE_BYTES (1024u * 1024u)
#endif

// The size of a record name, "+" and 8 digits, with its NUL.
constexpr hxsize_t c_hxesp_worm_store_record_name_size = 10;

// The longest record line, its '\n' included.
constexpr hxsize_t c_hxesp_worm_store_record_max = 11 + 1 + 8 + 1 + HXESP_WORM_STORE_NAME_MAX
	+ 1 + 20 + 1 + 64 + 1 + 64 + 1;

// The store's state that another task may show.
class hxesp_worm_store_summary {
public:
	// The number of commit records.
	uint32_t record_count;
	// The first 4 bytes of the chain, big endian.
	uint32_t chain_prefix;
	bool writable;
};

class hxesp_worm_store {
public:
	explicit hxesp_worm_store(uint64_t reserve_bytes_=HXESP_WORM_STORE_RESERVE_BYTES)
		: m_reserve_bytes_(reserve_bytes_), m_name_('\0'), m_chain_(0u) { }

	~hxesp_worm_store() { close(false); }

	// Ends the transfer. A write that is `complete_` is committed. Anything
	// else stays as it is on the card, uncommitted.
	void close(bool complete_);

	// Returns the chain of the last record, or 32 zero bytes before the first.
	hxattr_nodiscard const hxesp_worm_sha256_digest& chain(void) const { return m_chain_; }

	// Opens file `name_` to read. Fails while a transfer is open.
	hxattr_nodiscard bool open_read(const char* name_);

	// Creates file `name_`, a user file name that is not taken, to write. Fails
	// while a transfer is open or the store takes no writes.
	hxattr_nodiscard bool open_write(const char* name_);

	// Reads `size_` bytes, fewer only at the end of the file. Returns the count
	// or -1.
	int read(void* bytes_, size_t size_);

	hxattr_nodiscard uint32_t record_count(void) const { return m_next_index_ - 1u; }

	// Checks the records on the card. Returns whether the store takes writes.
	// Called once before any transfer.
	hxattr_nodiscard bool start(void);

	// May be called on any task.
	hxattr_nodiscard hxesp_worm_store_summary summary(void) const;

	// Returns whether `name_` may be written.
	hxattr_nodiscard static bool user_name_valid(const char* name_);

	hxattr_nodiscard bool writable(void) const { return m_writable_; }

	// Writes `size_` bytes after those already written. After a failure the
	// transfer takes no more bytes and is not committed. Fails once the write
	// would reach into the reserve.
	hxattr_nodiscard bool write(const void* bytes_, size_t size_);

private:
	hxesp_worm_store(const hxesp_worm_store&) = delete;
	void operator=(const hxesp_worm_store&) = delete;

	bool commit_(void);
	void publish_(void);
	bool record_check_(uint32_t index_, const char* record_, size_t record_size_);

	const uint64_t m_reserve_bytes_;

	// The open transfer's descriptor, or -1.
	int m_descriptor_ = -1;
	bool m_writing_ = false;
	// Set when a write fails. The transfer is then not committed.
	bool m_write_failed_ = false;
	hxarray<char, HXESP_WORM_STORE_NAME_MAX + 1> m_name_;
	uint64_t m_size_ = 0u;
	// The bytes the open write may use.
	uint64_t m_size_limit_ = 0u;
	hxesp_worm_sha256 m_file_hash_;

	uint32_t m_next_index_ = 1u;
	hxesp_worm_sha256_digest m_chain_;
	bool m_writable_ = false;

	// summary's copy. Each word is written and read whole.
	uint32_t m_shown_record_count_ = 0u;
	uint32_t m_shown_chain_prefix_ = 0u;
	uint32_t m_shown_writable_ = 0u;
};
