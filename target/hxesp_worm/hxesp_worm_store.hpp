#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The uploads on the card, each written once and read many times. Level 1.
//
// The store only creates files and folders and reads files, through
// hxesp_sdk_card.hpp. It never deletes, renames, truncates, appends to or
// rewrites a file, and nothing it links can. A write that does not finish
// leaves its partial file under its name, which is then taken.
//
// An upload is two files named by the Unix time the client gives it, as 8
// uppercase hexadecimal digits:
//
//   69A1B2C3.TXT  the manifest, a JSON listing of the archive, sent first
//   69A1B2C3.TXZ  the archive, sent next
//
// Both go in the folder of their month in UTC, as YYYYMM, such as 202612. The
// store makes the folder for the first upload of a month. It reads neither
// file. It takes an archive only as the next upload after the manifest of the
// same name, so every committed archive has its manifest in the record before
// it. Any time no file has is free. hxesp_worm_pack.py makes both files and
// describes the manifest, which only clients read.
//
// A finished upload is committed by creating a commit record, which is a new
// file too. Record n is named "+" and n as 8 decimal digits, from +00000001,
// and goes in the folder "+" and n / 1000 as 5 digits, such as +00012. It is
// one line of text:
//
//   hxesp_worm 2 <n> <name> <size> <sha256> <chain>
//
// where <sha256> is the SHA-256 of the file's bytes and <chain> is the SHA-256
// of the 32 bytes of the previous record's chain, or 32 zero bytes for record 1,
// followed by the record's text up to <chain> without its space. Both are 64
// lowercase hexadecimal digits. The chain of the last record commits to every
// record before it. A host that keeps an earlier chain value can show that no
// record before it was changed, and can check each file against its record.
//
// The records are also the store's index. A client reads them from +00000001
// on for the name of every upload, then reads the manifests to show what each
// archive holds without fetching it.
//
// At start the store finds the last record by searching for the highest that
// exists, and checks that the next two do not. The last record has to rebuild
// from the chain of the record before it, the files of both have to open, and
// an archive has to follow its manifest. Any fault and the store takes no writes until
// the card is looked at on a PC. Reads still work.
//
// The records before the last two, and the bytes of every file, are not read
// at start. FatFs finds each file by reading its folder from the start, so
// opening every record and file costs about 130 sector reads each with 1000
// uploads a month, some 20 minutes per 10000 uploads at 0.5 ms a read, and an
// archive can be gigabytes. The search takes about 1500 reads at 100000
// records. The chain is not keyed either: whoever can write the card can write
// a whole new chain that checks. So the check of every record and file is
// hxesp_worm_verify.py's, against a chain kept off the card.
//
// Files are read by their names alone. The store finds their folders.

#include "hxesp_worm_sha256.hpp"

#if !defined HXESP_WORM_STORE_RESERVE_BYTES
// The free space a write may not use. It keeps room for the commit records of
// files written up to it.
#define HXESP_WORM_STORE_RESERVE_BYTES (1024u * 1024u)
#endif

// The length of an upload's name, 8 digits, '.' and 3 letters.
constexpr hxsize_t c_hxesp_worm_store_name_length = 12;

// The size of a record name, "+" and 8 digits, with its NUL.
constexpr hxsize_t c_hxesp_worm_store_record_name_size = 10;

// The longest record line, its '\n' included.
constexpr hxsize_t c_hxesp_worm_store_record_max = 13 + 8 + 1
	+ c_hxesp_worm_store_name_length + 1 + 20 + 1 + 64 + 1 + 64 + 1;

// The kinds of file an upload's name gives.
enum class hxesp_worm_store_kind : uint8_t {
	manifest,
	archive
};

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

	// Ends the transfer. A write that is `complete_` is committed as finish
	// does. Anything else stays as it is on the card, uncommitted.
	void close(bool complete_) {
		if(complete_) {
			const bool committed = finish();
			(void)committed;
		}
		else {
			end_();
		}
	}

	// Ends a write and commits it. Returns whether it was committed. A write
	// that failed stays on the card, uncommitted, and the store goes on.
	hxattr_nodiscard bool finish(void);

	// Returns the chain of the last record, or 32 zero bytes before the first.
	hxattr_nodiscard const hxesp_worm_sha256_digest& chain(void) const { return m_chain_; }

	// Opens upload or record `name_` to read. Fails while a transfer is open.
	hxattr_nodiscard bool open_read(const char* name_);

	// Creates upload `name_` to write. Fails while a transfer is open, when the
	// store takes no writes, when the name is taken and when an archive does not
	// come right after its manifest.
	hxattr_nodiscard bool open_write(const char* name_);

	// Parses an upload's name. Sets `time_` and `kind_` and returns true when
	// `name_` is one.
	hxattr_nodiscard static bool name_parse(const char* name_, uint32_t& time_,
		hxesp_worm_store_kind& kind_);

	// Reads `size_` bytes, fewer only at the end of the file. Returns the count
	// or -1.
	int read(void* bytes_, size_t size_);

	hxattr_nodiscard uint32_t record_count(void) const { return m_next_index_ - 1u; }

	// Checks the records on the card. Returns whether the store takes writes.
	// Called once before any transfer.
	hxattr_nodiscard bool start(void);

	// May be called on any task.
	hxattr_nodiscard hxesp_worm_store_summary summary(void) const;

	hxattr_nodiscard bool writable(void) const { return m_writable_; }

	// Writes `size_` bytes after those already written. After a failure the
	// transfer takes no more bytes and is not committed. Fails once the write
	// would reach into the reserve.
	hxattr_nodiscard bool write(const void* bytes_, size_t size_);

private:
	hxesp_worm_store(const hxesp_worm_store&) = delete;
	void operator=(const hxesp_worm_store&) = delete;

	bool commit_(const hxesp_worm_sha256_digest& file_hash_);
	// Closes the open transfer. Returns whether the close succeeded.
	bool end_(void);
	void publish_(void);
	bool start_(void);

	const uint64_t m_reserve_bytes_;

	// The open transfer's descriptor, or -1.
	int m_descriptor_ = -1;
	bool m_writing_ = false;
	// Set when a write fails. The transfer is then not committed.
	bool m_write_failed_ = false;
	hxarray<char, c_hxesp_worm_store_name_length + 1> m_name_;
	hxesp_worm_store_kind m_kind_ = hxesp_worm_store_kind::manifest;
	uint32_t m_time_ = 0u;
	uint64_t m_size_ = 0u;
	// The bytes the open write may use.
	uint64_t m_size_limit_ = 0u;
	hxesp_worm_sha256 m_file_hash_;

	uint32_t m_next_index_ = 1u;
	hxesp_worm_sha256_digest m_chain_;
	bool m_writable_ = false;
	// Set when the last upload is a manifest. Its archive may come next.
	bool m_archive_expected_ = false;
	// That manifest's time.
	uint32_t m_manifest_time_ = 0u;

	// summary's copy. Each word is written and read whole.
	uint32_t m_shown_record_count_ = 0u;
	uint32_t m_shown_chain_prefix_ = 0u;
	uint32_t m_shown_writable_ = 0u;
};
