// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.
//
// Host tests of hxesp_worm_store and hxesp_worm_sha256. The card is the
// directory HXESP_SDK_CARD_ROOT under the working directory. test_store.sh
// builds and runs them.

#include <hx/hxtest.hpp>

#include "hxesp_sdk_card.hpp"
#include "hxesp_worm_sha256.hpp"
#include "hxesp_worm_store.hpp"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

HX_NS_USE

namespace {

constexpr size_t c_path_size = 96u;

// 2025-12-01 00:04:16 UTC.
constexpr uint32_t c_december = 0x692CDB80u;

// The free space the store sees. The tests do not depend on the host's disk.
uint64_t s_card_free_bytes = 1ull << 30;

} // namespace

extern "C" bool hxesp_sdk_card_free(uint64_t* free_bytes) {
	*free_bytes = s_card_free_bytes;
	return true;
}

namespace {

void card_path(const char* name, char (&path)[c_path_size]) {
	::snprintf(path, sizeof path, "%s/%s", HXESP_SDK_CARD_ROOT, name);
}

// Empties `path` and the folders in it. Test code only. The store cannot.
void directory_clear(const char* path) {
	DIR* const directory = ::opendir(path);
	hxassert_hard(directory != hxnull, "opendir %s", path);
	for(dirent* entry = ::readdir(directory); entry != hxnull; entry = ::readdir(directory)) {
		if(::strcmp(entry->d_name, ".") == 0 || ::strcmp(entry->d_name, "..") == 0) {
			continue;
		}
		char entry_path[512];
		const int path_length = ::snprintf(entry_path, sizeof entry_path, "%s/%s", path,
			entry->d_name);
		hxassert_hard(path_length > 0 && path_length < static_cast<int>(sizeof entry_path),
			"path");
		struct stat status;
		hxassert_hard(::stat(entry_path, &status) == 0, "stat %s", entry_path);
		if(S_ISDIR(status.st_mode)) {
			directory_clear(entry_path);
			::rmdir(entry_path);
		}
		else {
			::unlink(entry_path);
		}
	}
	::closedir(directory);
}

void card_clear(void) {
	::mkdir(HXESP_SDK_CARD_ROOT, 0777);
	directory_clear(HXESP_SDK_CARD_ROOT);
}

bool card_exists(const char* name) {
	char path[c_path_size];
	card_path(name, path);
	struct stat status;
	return ::stat(path, &status) == 0;
}

// Returns the size of `name` on the card, or -1.
long card_size(const char* name) {
	char path[c_path_size];
	card_path(name, path);
	struct stat status;
	return ::stat(path, &status) == 0 ? static_cast<long>(status.st_size) : -1;
}

void card_unlink(const char* name) {
	char path[c_path_size];
	card_path(name, path);
	::unlink(path);
}

// Changes the byte at `offset` of `name`. Test code only.
void card_flip(const char* name, long offset) {
	char path[c_path_size];
	card_path(name, path);
	const int descriptor = ::open(path, O_RDWR);
	hxassert_hard(descriptor >= 0, "open %s", path);
	uint8_t byte = 0u;
	hxassert_hard(::pread(descriptor, &byte, 1u, offset) == 1, "pread");
	byte ^= 0x01u;
	hxassert_hard(::pwrite(descriptor, &byte, 1u, offset) == 1, "pwrite");
	::close(descriptor);
}

void card_truncate(const char* name, long size) {
	char path[c_path_size];
	card_path(name, path);
	hxassert_hard(::truncate(path, size) == 0, "truncate");
}

void hex(const hxesp_worm_sha256_digest& digest, char (&text)[65]) {
	for(hxsize_t byte_index = 0; byte_index < c_hxesp_worm_sha256_size; ++byte_index) {
		::snprintf(text + byte_index * 2, 3, "%02x", static_cast<unsigned int>(digest[byte_index]));
	}
}

uint8_t pattern(uint8_t seed, size_t offset) {
	return static_cast<uint8_t>(seed + offset * 7u);
}

void upload_name(uint32_t time, const char* extension, char (&name)[16]) {
	::snprintf(name, sizeof name, "%08X.%s", static_cast<unsigned int>(time), extension);
}

// Writes `size` bytes of `text` or of a pattern seeded by `seed` as `name`.
// Returns whether finish reported it committed.
bool store_put(hxesp_worm_store& store, const char* name, size_t size, uint8_t seed,
		const char* text=hxnull) {
	const uint32_t count_before = store.record_count();
	if(!store.open_write(name)) {
		return false;
	}
	uint8_t block[512];
	size_t written = 0u;
	bool result = true;
	while(written < size) {
		const size_t part = size - written < sizeof block ? size - written : sizeof block;
		for(size_t byte_index = 0u; byte_index < part; ++byte_index) {
			block[byte_index] = text != hxnull ? static_cast<uint8_t>(text[written + byte_index])
				: pattern(seed, written + byte_index);
		}
		if(!store.write(block, part)) {
			result = false;
			break;
		}
		written += part;
	}
	// As the file server does: the last block's write finishes the upload, and
	// lwIP's close after it changes nothing.
	const bool committed = result && store.finish();
	store.close(false);
	EXPECT_EQ(store.record_count(), count_before + (committed ? 1u : 0u));
	return committed;
}

// Returns the SHA-256 of the pattern as lowercase hex.
void pattern_hash(size_t size, uint8_t seed, char (&text)[65]) {
	hxesp_worm_sha256 hash;
	for(size_t offset = 0u; offset < size; ++offset) {
		const uint8_t byte = pattern(seed, offset);
		hash.add(&byte, 1u);
	}
	hxesp_worm_sha256_digest digest;
	hash.finish(digest);
	hex(digest, text);
}

// Writes a manifest of an archive of `size` bytes of the pattern, as
// hxesp_worm_pack.py would. The store never reads it.
bool manifest_put(hxesp_worm_store& store, uint32_t time, size_t size, uint8_t seed) {
	char hash_text[65];
	pattern_hash(size, seed, hash_text);
	char manifest[320];
	const int manifest_size = ::snprintf(manifest, sizeof manifest,
		"{\n \"format\": \"hxesp_worm manifest 1\",\n"
		" \"archive\": {\"size\": %zu, \"sha256\": \"%s\"},\n \"entries\": [\n"
		"  {\"path\": \"a.txt\", \"type\": \"file\", \"size\": 3, \"mode\": \"0644\", "
		"\"mtime\": 0}\n ]\n}\n", size, hash_text);
	char name[16];
	upload_name(time, "TXT", name);
	return store_put(store, name, static_cast<size_t>(manifest_size), 0u, manifest);
}

// Uploads a manifest and its archive.
bool upload(hxesp_worm_store& store, uint32_t time, size_t size, uint8_t seed) {
	char name[16];
	upload_name(time, "TXZ", name);
	return manifest_put(store, time, size, seed) && store_put(store, name, size, seed);
}

// Reads `name` back through the store and compares it to the pattern.
bool store_matches(hxesp_worm_store& store, const char* name, size_t size, uint8_t seed) {
	if(!store.open_read(name)) {
		return false;
	}
	uint8_t block[300];
	size_t read_size = 0u;
	bool result = true;
	for(;;) {
		const int part = store.read(block, sizeof block);
		if(part < 0) {
			result = false;
			break;
		}
		for(int byte_index = 0; byte_index < part; ++byte_index) {
			if(block[byte_index] != pattern(seed, read_size + static_cast<size_t>(byte_index))) {
				result = false;
			}
		}
		read_size += static_cast<size_t>(part);
		if(static_cast<size_t>(part) < sizeof block) {
			break;
		}
	}
	store.close(false);
	return result && read_size == size;
}

// A fresh card with three committed uploads, six records.
void card_three(hxesp_worm_store& store) {
	card_clear();
	hxassert_hard(store.start(), "start");
	hxassert_hard(upload(store, c_december + 1u, 1000u, 1u), "one");
	hxassert_hard(upload(store, c_december + 2u, 0u, 2u), "two");
	hxassert_hard(upload(store, c_december + 3u, 1536u, 3u), "three");
}

} // namespace

// FIPS 180-4 examples, and one million 'a' added in uneven parts.
TEST(hxesp_worm_sha256, vectors) {
	hxesp_worm_sha256 hash;
	hxesp_worm_sha256_digest digest;
	char text[65];

	hash.finish(digest);
	hex(digest, text);
	EXPECT_EQ(::strcmp(text, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), 0);

	hash.add("abc", 3u);
	hash.finish(digest);
	hex(digest, text);
	EXPECT_EQ(::strcmp(text, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), 0);

	const char two_blocks[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
	hash.add(two_blocks, sizeof two_blocks - 1u);
	hash.finish(digest);
	hex(digest, text);
	EXPECT_EQ(::strcmp(text, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), 0);

	char a_block[997];
	::memset(a_block, 'a', sizeof a_block);
	size_t added = 0u;
	for(size_t part = 1u; added < 1000000u; part = part * 3u % sizeof a_block + 1u) {
		const size_t size = 1000000u - added < part ? 1000000u - added : part;
		hash.add(a_block, size);
		added += size;
	}
	hash.finish(digest);
	hex(digest, text);
	EXPECT_EQ(::strcmp(text, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"), 0);
}

TEST(hxesp_worm_store, write_read_restart) {
	card_clear();
	hxesp_worm_store store;
	ASSERT_TRUE(store.start());
	EXPECT_EQ(store.record_count(), 0u);
	const size_t sizes[] = { 0u, 1u, 511u, 512u, 513u, 1536u, 70000u };
	char name[16];
	for(hxsize_t size_index = 0; size_index < hxsize(sizes); ++size_index) {
		const uint32_t time = c_december + static_cast<uint32_t>(size_index) * 10u;
		EXPECT_TRUE(upload(store, time, sizes[size_index], static_cast<uint8_t>(size_index)));
		upload_name(time, "TXZ", name);
		char path[c_path_size];
		::snprintf(path, sizeof path, "202512/%s", name);
		EXPECT_EQ(card_size(path), static_cast<long>(sizes[size_index]));
		upload_name(time, "TXT", name);
		::snprintf(path, sizeof path, "202512/%s", name);
		EXPECT_TRUE(card_size(path) > 0);
	}
	EXPECT_EQ(store.record_count(), static_cast<uint32_t>(hxsize(sizes) * 2));
	for(hxsize_t size_index = 0; size_index < hxsize(sizes); ++size_index) {
		upload_name(c_december + static_cast<uint32_t>(size_index) * 10u, "TXZ", name);
		EXPECT_TRUE(store_matches(store, name, sizes[size_index], static_cast<uint8_t>(size_index)));
	}
	EXPECT_TRUE(card_exists("+00000/+00000014"));
	EXPECT_FALSE(card_exists("+00000/+00000015"));
	EXPECT_TRUE(store.open_read("+00000014"));
	store.close(false);
	EXPECT_FALSE(store.open_read("+00000015"));

	// The manifest comes back as it was sent.
	ASSERT_TRUE(store.open_read("692CDB80.TXT"));
	char manifest[320];
	const int manifest_size = store.read(manifest, sizeof manifest - 1u);
	store.close(false);
	ASSERT_TRUE(manifest_size > 0);
	manifest[manifest_size] = '\0';
	EXPECT_TRUE(::strstr(manifest, "\"archive\": {\"size\": 0, \"sha256\": \"e3b0c442") != hxnull);
	EXPECT_TRUE(::strstr(manifest, "\"path\": \"a.txt\"") != hxnull);

	// A second store finds the same records and chain.
	hxesp_worm_store restarted;
	ASSERT_TRUE(restarted.start());
	EXPECT_EQ(restarted.record_count(), store.record_count());
	EXPECT_EQ(::memcmp(restarted.chain().data(), store.chain().data(), 32u), 0);
	EXPECT_TRUE(upload(restarted, c_december + 1000u, 10u, 9u));
	EXPECT_EQ(restarted.record_count(), 16u);
	EXPECT_NE(::memcmp(restarted.chain().data(), store.chain().data(), 32u), 0);
	const hxesp_worm_store_summary summary = restarted.summary();
	EXPECT_EQ(summary.record_count, 16u);
	EXPECT_TRUE(summary.writable);
	EXPECT_EQ(summary.chain_prefix, (static_cast<uint32_t>(restarted.chain()[0]) << 24)
		| (static_cast<uint32_t>(restarted.chain()[1]) << 16)
		| (static_cast<uint32_t>(restarted.chain()[2]) << 8)
		| static_cast<uint32_t>(restarted.chain()[3]));
}

// Each upload's manifest and archive go in the folder of its month in UTC.
TEST(hxesp_worm_store, month_folders) {
	struct month_case {
		uint32_t time;
		const char* folder;
	};
	const month_case month_cases[] = {
		// In order, because each upload's time is later than the last.
		{ 0u, "197001" },
		{ 951868799u, "200002" },  // 2000-02-29 23:59:59
		{ 951868800u, "200003" },
		{ c_december, "202512" },
		{ 1767225599u, "202512" },
		{ 1767225600u, "202601" },
		{ 4107542399u, "210002" }, // 2100-02-28 23:59:59, not a leap year
		{ 4107542400u, "210003" },
		{ 0xFFFFFFFFu, "210602" },
	};
	card_clear();
	hxesp_worm_store store;
	ASSERT_TRUE(store.start());
	for(hxsize_t case_index = 0; case_index < hxsize(month_cases); ++case_index) {
		const uint32_t time = month_cases[case_index].time;
		EXPECT_TRUE(upload(store, time, 5u, 5u));
		const char* const extensions[] = { "TXT", "TXZ" };
		for(const char* extension : extensions) {
			char name[16];
			upload_name(time, extension, name);
			char path[c_path_size];
			::snprintf(path, sizeof path, "%s/%s", month_cases[case_index].folder, name);
			EXPECT_TRUE(card_exists(path));
			hxwarn(card_exists(path), "not in %s: %s", month_cases[case_index].folder, name);
		}
		char name[16];
		upload_name(time, "TXZ", name);
		EXPECT_TRUE(store_matches(store, name, 5u, 5u));
	}
	// Nothing is in the root but the month and record folders.
	EXPECT_FALSE(card_exists("692CDB80.TXZ"));
	EXPECT_FALSE(card_exists("692CDB80.TXT"));
	// The time is the client's. A time taken in any month is refused.
	EXPECT_FALSE(manifest_put(store, 0xFFFFFFFFu, 1u, 1u));
	EXPECT_FALSE(manifest_put(store, 0u, 1u, 1u));
	hxesp_worm_store restarted;
	EXPECT_TRUE(restarted.start());
	EXPECT_EQ(restarted.record_count(), static_cast<uint32_t>(hxsize(month_cases) * 2));
}

// Record 1000 starts the second record folder.
TEST(hxesp_worm_store, record_folders) {
	card_clear();
	hxesp_worm_store store;
	ASSERT_TRUE(store.start());
	for(uint32_t pair_index = 0u; pair_index < 501u; ++pair_index) {
		ASSERT_TRUE(upload(store, c_december + pair_index, 1u, 0u));
	}
	EXPECT_TRUE(card_exists("+00000/+00000999"));
	EXPECT_TRUE(card_exists("+00001/+00001000"));
	EXPECT_TRUE(card_exists("+00001/+00001002"));
	hxesp_worm_store restarted;
	EXPECT_TRUE(restarted.start());
	EXPECT_EQ(restarted.record_count(), 1002u);
	card_unlink("+00001/+00001000");
	hxesp_worm_store gap;
	EXPECT_FALSE(gap.start());
}

// An archive is taken only as the next upload after its own manifest. A
// manifest is taken at any time no file has, earlier ones too.
TEST(hxesp_worm_store, order) {
	card_clear();
	hxesp_worm_store store;
	ASSERT_TRUE(store.start());
	EXPECT_FALSE(store.open_write("692CDB80.TXZ"));
	ASSERT_TRUE(manifest_put(store, c_december, 4u, 4u));
	EXPECT_FALSE(store.open_write("692CDB81.TXZ"));
	EXPECT_FALSE(store.open_write("692CDB80.TXT"));
	EXPECT_FALSE(card_exists("202512/692CDB81.TXZ"));
	EXPECT_TRUE(store_put(store, "692CDB80.TXZ", 4u, 4u));
	EXPECT_FALSE(store.open_write("692CDB80.TXZ"));

	// A manifest whose archive never comes is passed by the next manifest, and
	// its archive is refused after that.
	ASSERT_TRUE(manifest_put(store, c_december + 5u, 4u, 4u));
	ASSERT_TRUE(manifest_put(store, c_december + 6u, 4u, 4u));
	EXPECT_FALSE(store.open_write("692CDB85.TXZ"));
	EXPECT_TRUE(store_put(store, "692CDB86.TXZ", 4u, 4u));
	EXPECT_EQ(store.record_count(), 5u);

	// An earlier time is as good as any other that is free.
	EXPECT_TRUE(upload(store, c_december - 1000u, 4u, 4u));
	EXPECT_TRUE(card_exists("202511/692CD798.TXT"));
	EXPECT_TRUE(card_exists("202511/692CD798.TXZ"));
	EXPECT_EQ(store.record_count(), 7u);

	// A restart after an archive takes no archive, and one after a manifest
	// takes its archive.
	{
		hxesp_worm_store restarted;
		EXPECT_TRUE(restarted.start());
		EXPECT_EQ(restarted.record_count(), 7u);
		EXPECT_FALSE(restarted.open_write("692CD798.TXZ"));
		EXPECT_FALSE(restarted.open_write("692CDB86.TXT"));
		ASSERT_TRUE(manifest_put(restarted, c_december + 7u, 4u, 4u));
	}
	hxesp_worm_store restarted;
	EXPECT_TRUE(restarted.start());
	EXPECT_FALSE(restarted.open_write("692CDB86.TXZ"));
	EXPECT_TRUE(store_put(restarted, "692CDB87.TXZ", 4u, 4u));
	EXPECT_EQ(restarted.record_count(), 9u);
}

// The store reads neither file. Any bytes are a manifest, and an archive of
// any size follows it.
TEST(hxesp_worm_store, opaque) {
	card_clear();
	hxesp_worm_store store;
	ASSERT_TRUE(store.start());
	const char* const manifests[] = { "", "not json\n", "{", "\x01\xff\xfe" };
	uint32_t time = c_december;
	for(hxsize_t manifest_index = 0; manifest_index < hxsize(manifests); ++manifest_index) {
		char name[16];
		upload_name(++time, "TXT", name);
		EXPECT_TRUE(store_put(store, name, ::strlen(manifests[manifest_index]), 0u,
			manifests[manifest_index]));
		upload_name(time, "TXZ", name);
		EXPECT_TRUE(store_put(store, name, 100u * manifest_index, 1u));
		EXPECT_TRUE(store_matches(store, name, 100u * manifest_index, 1u));
	}
	// A manifest bigger than an archive.
	char name[16];
	upload_name(++time, "TXT", name);
	EXPECT_TRUE(store_put(store, name, 3u << 20, 2u));
	upload_name(time, "TXZ", name);
	EXPECT_TRUE(store_put(store, name, 1u, 2u));
	EXPECT_EQ(store.record_count(), 10u);
	hxesp_worm_store restarted;
	EXPECT_TRUE(restarted.start());
	EXPECT_EQ(restarted.record_count(), 10u);
}

TEST(hxesp_worm_store, no_overwrite) {
	hxesp_worm_store store;
	card_three(store);
	const long record_size = card_size("+00000/+00000006");
	EXPECT_FALSE(store.open_write("692CDB81.TXT"));
	EXPECT_FALSE(store.open_write("692CDB81.TXZ"));
	EXPECT_FALSE(store.open_write("692CDB83.TXT"));
	EXPECT_FALSE(store.open_write("692CDB83.TXZ"));
	EXPECT_TRUE(store_matches(store, "692CDB81.TXZ", 1000u, 1u));
	EXPECT_TRUE(store_matches(store, "692CDB83.TXZ", 1536u, 3u));
	EXPECT_EQ(store.record_count(), 6u);
	EXPECT_EQ(card_size("+00000/+00000006"), record_size);

	// Records can be read and never written.
	EXPECT_TRUE(store.open_read("+00000001"));
	store.close(false);
	EXPECT_FALSE(store.open_write("+00000001"));
	EXPECT_FALSE(store.open_write("+00000007"));
	EXPECT_FALSE(store.open_write("+00000/+00000007"));
	EXPECT_EQ(store.record_count(), 6u);
}

TEST(hxesp_worm_store, names) {
	const char* const invalid_names[] = {
		"", ".", "..", "../x", "a/b", "/a", "a\\b", "692CDB80", "692CDB80.", "692CDB80.txt",
		"692cdb80.TXT", "692CDB80.TXZ.", "692CDB80.TAR", "692CDB80.MAN", "692CDB8.TXT",
		"0692CDB80.TXT", "692CDB8G.TXT", " 92CDB80.TXT", "692CDB80 TXT", "692CDB80.TXT ",
		"+0692CDB80.TXT", "202512/692CDB80.TXT", "+00000001", "x.TXT", "692CDB80.TXT\n"
	};
	card_clear();
	hxesp_worm_store store;
	ASSERT_TRUE(store.start());
	for(hxsize_t name_index = 0; name_index < hxsize(invalid_names); ++name_index) {
		uint32_t time = 0u;
		hxesp_worm_store_kind kind = hxesp_worm_store_kind::manifest;
		EXPECT_FALSE(hxesp_worm_store::name_parse(invalid_names[name_index], time, kind));
		EXPECT_FALSE(store.open_write(invalid_names[name_index]));
	}
	EXPECT_FALSE(store.open_write(hxnull));
	EXPECT_FALSE(store.open_read(hxnull));
	EXPECT_FALSE(store.open_read("../hxesp_worm_store_test"));
	EXPECT_FALSE(store.open_read("."));
	EXPECT_FALSE(store.open_read("+00000000"));
	EXPECT_FALSE(store.open_read("+0000000a"));
	EXPECT_FALSE(store.open_read("+000000001"));

	uint32_t time = 0u;
	hxesp_worm_store_kind kind = hxesp_worm_store_kind::manifest;
	EXPECT_TRUE(hxesp_worm_store::name_parse("ABCDEF09.TXZ", time, kind));
	EXPECT_EQ(time, 0xABCDEF09u);
	EXPECT_TRUE(kind == hxesp_worm_store_kind::archive);
	EXPECT_TRUE(hxesp_worm_store::name_parse("00000000.TXT", time, kind));
	EXPECT_EQ(time, 0u);
	EXPECT_TRUE(kind == hxesp_worm_store_kind::manifest);

	// The card's own rule, which hxesp_sdk applies to every client.
	const char* const card_invalid[] = {
		"", ".", "..", "/", "a/", "/a", "a//b", "a/b/c", "a/.b", ".a/b", "a/..", "a\\b", "a b",
		"123456789012345678901234567890123"
	};
	for(hxsize_t name_index = 0; name_index < hxsize(card_invalid); ++name_index) {
		EXPECT_FALSE(hxesp_sdk_card_name_valid(card_invalid[name_index]));
		hxwarn(!hxesp_sdk_card_name_valid(card_invalid[name_index]), "card took %s",
			card_invalid[name_index]);
	}
	EXPECT_TRUE(hxesp_sdk_card_name_valid("a"));
	EXPECT_TRUE(hxesp_sdk_card_name_valid("202512/692CDB80.TXZ"));
	EXPECT_TRUE(hxesp_sdk_card_name_valid("+00000/+00000001"));
	EXPECT_EQ(hxesp_sdk_card_mkdir("a/b"), -1);
	EXPECT_EQ(hxesp_sdk_card_mkdir(".."), -1);
	EXPECT_EQ(hxesp_sdk_card_mkdir("folder"), 0);
	EXPECT_EQ(hxesp_sdk_card_mkdir("folder"), -1);
	EXPECT_EQ(errno, EEXIST);
}

namespace {

// The card's rule written another way: 1 to HXESP_SDK_CARD_NAME_MAX characters
// of [A-Za-z0-9._+-/], at most one '/', and no part empty or starting with '.'.
bool card_name_reference(const char* name) {
	const size_t name_length = ::strlen(name);
	if(name_length == 0u || name_length > HXESP_SDK_CARD_NAME_MAX) {
		return false;
	}
	size_t slash_count = 0u;
	for(size_t name_index = 0u; name_index < name_length; ++name_index) {
		const char name_character = name[name_index];
		if(name_character == '/') {
			++slash_count;
		}
		else if(!((name_character >= 'A' && name_character <= 'Z')
				|| (name_character >= 'a' && name_character <= 'z')
				|| (name_character >= '0' && name_character <= '9')
				|| ::strchr("._+-", name_character) != hxnull)) {
			return false;
		}
	}
	if(slash_count > 1u) {
		return false;
	}
	for(const char* part = name;;) {
		const char* const part_end = ::strchr(part, '/');
		const size_t part_length = part_end != hxnull ? static_cast<size_t>(part_end - part)
			: ::strlen(part);
		if(part_length == 0u || part[0] == '.') {
			return false;
		}
		if(part_end == hxnull) {
			return true;
		}
		part = part_end + 1;
	}
}

} // namespace

// Every name of up to 4 characters from an alphabet of the hard cases, and
// random names up to past the longest.
TEST(hxesp_sdk_card, name_rule) {
	const char alphabet[] = { 'a', '.', '/', '\\', '+', ':', ' ', '\x80' };
	const size_t alphabet_size = sizeof alphabet;
	char name[40];
	size_t disagreements = 0u;
	size_t valid_count = 0u;
	for(size_t name_length = 0u; name_length <= 4u; ++name_length) {
		size_t combination_count = 1u;
		for(size_t name_index = 0u; name_index < name_length; ++name_index) {
			combination_count *= alphabet_size;
		}
		for(size_t combination = 0u; combination < combination_count; ++combination) {
			size_t digits = combination;
			for(size_t name_index = 0u; name_index < name_length; ++name_index) {
				name[name_index] = alphabet[digits % alphabet_size];
				digits /= alphabet_size;
			}
			name[name_length] = '\0';
			const bool valid = hxesp_sdk_card_name_valid(name);
			valid_count += valid ? 1u : 0u;
			if(valid != card_name_reference(name)) {
				++disagreements;
				hxwarn(false, "card name rule differs on \"%s\"", name);
			}
		}
	}
	const char random_alphabet[] = "aZ09._-+/./\\ :~*\x01\xff";
	uint32_t random_state = 12345u;
	for(size_t trial = 0u; trial < 200000u; ++trial) {
		random_state = random_state * 1664525u + 1013904223u;
		const size_t name_length = (random_state >> 8) % 36u;
		for(size_t name_index = 0u; name_index < name_length; ++name_index) {
			random_state = random_state * 1664525u + 1013904223u;
			name[name_index] = random_alphabet[(random_state >> 8) % (sizeof random_alphabet - 1u)];
		}
		name[name_length] = '\0';
		const bool valid = hxesp_sdk_card_name_valid(name);
		valid_count += valid ? 1u : 0u;
		if(valid != card_name_reference(name)) {
			++disagreements;
			hxwarn(false, "card name rule differs on \"%s\"", name);
		}
	}
	EXPECT_EQ(disagreements, 0u);
	EXPECT_TRUE(valid_count > 1000u);
}

// A write that does not finish is kept and not committed, and its name is
// taken.
TEST(hxesp_worm_store, aborted_write) {
	hxesp_worm_store store;
	card_three(store);
	ASSERT_TRUE(store.open_write("692CDB90.TXT"));
	EXPECT_FALSE(store.open_write("692CDB91.TXT"));
	EXPECT_FALSE(store.open_read("692CDB81.TXZ"));
	uint8_t bytes[700];
	::memset(bytes, 0x5a, sizeof bytes);
	EXPECT_TRUE(store.write(bytes, sizeof bytes));
	EXPECT_EQ(store.read(bytes, sizeof bytes), -1);
	store.close(false);
	EXPECT_EQ(store.record_count(), 6u);
	EXPECT_FALSE(card_exists("+00000/+00000007"));
	EXPECT_EQ(card_size("202512/692CDB90.TXT"), 700l);
	EXPECT_FALSE(store.open_write("692CDB90.TXT"));
	EXPECT_EQ(card_size("202512/692CDB90.TXT"), 700l);

	// An archive that does not finish is kept too.
	ASSERT_TRUE(manifest_put(store, c_december + 0x20u, 1000u, 7u));
	ASSERT_TRUE(store.open_write("692CDBA0.TXZ"));
	EXPECT_TRUE(store.write(bytes, 100u));
	store.close(false);
	EXPECT_EQ(store.record_count(), 7u);
	EXPECT_FALSE(store.open_write("692CDBA0.TXZ"));

	// The store still takes writes, and a restart agrees.
	EXPECT_TRUE(upload(store, c_december + 0x30u, 4u, 4u));
	EXPECT_EQ(store.record_count(), 9u);
	hxesp_worm_store restarted;
	EXPECT_TRUE(restarted.start());
	EXPECT_EQ(restarted.record_count(), 9u);
}

// A write past the free space less the reserve fails, is kept and is not
// committed, even when the transfer then reports that it finished.
TEST(hxesp_worm_store, reserve) {
	card_clear();
	s_card_free_bytes = (1u << 20) + (64u << 10);
	hxesp_worm_store store(1u << 20);
	ASSERT_TRUE(store.start());
	ASSERT_TRUE(manifest_put(store, c_december, 2u << 20, 1u));
	ASSERT_TRUE(store.open_write("692CDB80.TXZ"));
	uint8_t block[4096];
	::memset(block, 0xa5, sizeof block);
	size_t written = 0u;
	while(written < (1u << 20) && store.write(block, sizeof block)) {
		written += sizeof block;
	}
	EXPECT_EQ(written, static_cast<size_t>(64u << 10));
	EXPECT_FALSE(store.write(block, 1u));
	store.close(true);
	EXPECT_EQ(store.record_count(), 1u);
	EXPECT_FALSE(card_exists("+00000/+00000002"));
	EXPECT_EQ(card_size("202512/692CDB80.TXZ"), static_cast<long>(written));

	// No write starts with no room past the reserve.
	s_card_free_bytes = 1u << 20;
	EXPECT_FALSE(store.open_write("692CDB81.TXT"));
	EXPECT_FALSE(card_exists("202512/692CDB81.TXT"));
	s_card_free_bytes = 1ull << 30;
}

// Each change to the last two records or their files, and a gap after the last
// record, fails the start. Reads still work and writes do not.
TEST(hxesp_worm_store, tampering) {
	struct tamper_case {
		const char* name;
		void (*tamper)(void);
	};
	const tamper_case tamper_cases[] = {
		{ "last record byte", [] { card_flip("+00000/+00000006", 40); } },
		{ "last record newline",
			[] { card_flip("+00000/+00000006", card_size("+00000/+00000006") - 1); } },
		{ "last record truncated", [] { card_truncate("+00000/+00000006", 50); } },
		{ "last record emptied", [] { card_truncate("+00000/+00000006", 0); } },
		{ "chain before the last",
			[] { card_flip("+00000/+00000005", card_size("+00000/+00000005") - 10); } },
		{ "record before the last emptied", [] { card_truncate("+00000/+00000005", 0); } },
		{ "record before the last deleted", [] { card_unlink("+00000/+00000005"); } },
		{ "first record deleted", [] { card_unlink("+00000/+00000001"); } },
		{ "last archive deleted", [] { card_unlink("202512/692CDB83.TXZ"); } },
		{ "last manifest deleted", [] { card_unlink("202512/692CDB83.TXT"); } },
		{ "record after a gap", [] {
			const int descriptor = ::open(HXESP_SDK_CARD_ROOT "/+00000/+00000008",
				O_WRONLY | O_CREAT | O_EXCL, 0666);
			::close(descriptor);
		} },
	};
	for(hxsize_t case_index = 0; case_index < hxsize(tamper_cases); ++case_index) {
		hxesp_worm_store store;
		card_three(store);
		tamper_cases[case_index].tamper();
		hxesp_worm_store restarted;
		EXPECT_FALSE(restarted.start());
		EXPECT_FALSE(restarted.writable());
		EXPECT_FALSE(restarted.summary().writable);
		EXPECT_FALSE(restarted.open_write("692CDB90.TXT"));
		EXPECT_FALSE(card_exists("202512/692CDB90.TXT"));
		EXPECT_TRUE(store_matches(restarted, "692CDB81.TXZ", 1000u, 1u));
		hxwarn(!restarted.writable(), "not detected: %s", tamper_cases[case_index].name);
	}
}

// Changes before the last two records, and changes to the bytes of any file,
// are not seen at start. They are left to hxesp_worm_verify.py, which
// test_store.sh runs on cards changed the same way. The store still never
// writes over a name that exists.
TEST(hxesp_worm_store, earlier_changes) {
	struct tamper_case {
		const char* name;
		void (*tamper)(void);
	};
	const tamper_case tamper_cases[] = {
		{ "record byte", [] { card_flip("+00000/+00000002", 40); } },
		{ "archive deleted", [] { card_unlink("202512/692CDB81.TXZ"); } },
		{ "manifest changed", [] { card_flip("202512/692CDB82.TXT", 30); } },
		{ "last archive changed", [] { card_flip("202512/692CDB83.TXZ", 30); } },
		{ "last manifest changed", [] { card_flip("202512/692CDB83.TXT", 30); } },
	};
	for(hxsize_t case_index = 0; case_index < hxsize(tamper_cases); ++case_index) {
		hxesp_worm_store store;
		card_three(store);
		tamper_cases[case_index].tamper();
		hxesp_worm_store restarted;
		EXPECT_TRUE(restarted.start());
		EXPECT_EQ(restarted.record_count(), 6u);
		EXPECT_EQ(::memcmp(restarted.chain().data(), store.chain().data(), 32u), 0);
		EXPECT_FALSE(restarted.open_write("692CDB81.TXZ"));
	}
}

// A last manifest whose archive has not come is found at start, and its archive
// is still taken. Deleting it fails the start.
TEST(hxesp_worm_store, last_manifest) {
	hxesp_worm_store store;
	card_three(store);
	ASSERT_TRUE(manifest_put(store, c_december + 4u, 10u, 4u));
	{
		hxesp_worm_store restarted;
		EXPECT_TRUE(restarted.start());
		EXPECT_FALSE(restarted.open_write("692CDB83.TXZ"));
	}
	card_unlink("202512/692CDB84.TXT");
	hxesp_worm_store restarted;
	EXPECT_FALSE(restarted.start());
	EXPECT_FALSE(restarted.open_write("692CDB84.TXZ"));
}

// A last record of an archive after another upload's manifest fails the start,
// even when whoever wrote it to the card made its chain right.
TEST(hxesp_worm_store, archive_out_of_order) {
	card_clear();
	hxesp_worm_store store;
	ASSERT_TRUE(store.start());
	ASSERT_TRUE(manifest_put(store, c_december, 4u, 4u));
	// The record the store would write for 692CDB81.TXZ, with its chain.
	char hash_text[65];
	pattern_hash(4u, 4u, hash_text);
	char record[256];
	int record_size = ::snprintf(record, sizeof record, "hxesp_worm 2 2 692CDB81.TXZ 4 %s",
		hash_text);
	hxesp_worm_sha256 chain_hash;
	chain_hash.add(store.chain().data(), 32u);
	chain_hash.add(record, static_cast<size_t>(record_size));
	hxesp_worm_sha256_digest chain;
	chain_hash.finish(chain);
	char chain_text[65];
	hex(chain, chain_text);
	record_size += ::snprintf(record + record_size, sizeof record - static_cast<size_t>(record_size),
		" %s\n", chain_text);
	char path[c_path_size];
	card_path("+00000/+00000002", path);
	int descriptor = ::open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
	ASSERT_TRUE(descriptor >= 0);
	ASSERT_TRUE(::write(descriptor, record, static_cast<size_t>(record_size)) == record_size);
	::close(descriptor);
	card_path("202512/692CDB81.TXZ", path);
	descriptor = ::open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
	ASSERT_TRUE(descriptor >= 0);
	ASSERT_TRUE(::write(descriptor, "\x04\x0b\x12\x19", 4u) == 4);
	::close(descriptor);
	hxesp_worm_store restarted;
	EXPECT_FALSE(restarted.start());

	// The same record for 692CDB80.TXZ is taken.
	::unlink(path);
	card_unlink("+00000/+00000002");
	ASSERT_TRUE(store_put(store, "692CDB80.TXZ", 4u, 4u));
	hxesp_worm_store checked;
	EXPECT_TRUE(checked.start());
	EXPECT_EQ(checked.record_count(), 2u);
}

// A last record that names a different file, made by someone who can write the
// card, is caught because its chain no longer matches.
TEST(hxesp_worm_store, forged_record) {
	hxesp_worm_store store;
	card_three(store);
	ASSERT_TRUE(manifest_put(store, c_december + 4u, 10u, 4u));
	char path[c_path_size];
	card_path("+00000/+00000007", path);
	const int descriptor = ::open(path, O_RDWR);
	ASSERT_TRUE(descriptor >= 0);
	char record[256];
	const ssize_t record_size = ::read(descriptor, record, sizeof record);
	ASSERT_TRUE(record_size > 30);
	char* const name = ::strstr(record, " 692CDB84.TXT ");
	ASSERT_TRUE(name != hxnull);
	name[8] = '5';
	ASSERT_TRUE(::pwrite(descriptor, record, static_cast<size_t>(record_size), 0) == record_size);
	::close(descriptor);
	::rename(HXESP_SDK_CARD_ROOT "/202512/692CDB84.TXT", HXESP_SDK_CARD_ROOT "/202512/692CDB85.TXT");
	hxesp_worm_store restarted;
	EXPECT_FALSE(restarted.start());
}

// Deleting the last record is not seen on the device, because nothing on the
// card is left to show it. The file keeps its name, and a host that kept the
// chain sees the change.
TEST(hxesp_worm_store, last_record_deleted) {
	hxesp_worm_store store;
	card_three(store);
	hxesp_worm_sha256_digest chain = store.chain();
	card_unlink("+00000/+00000006");
	hxesp_worm_store restarted;
	EXPECT_TRUE(restarted.start());
	EXPECT_EQ(restarted.record_count(), 5u);
	EXPECT_NE(::memcmp(restarted.chain().data(), chain.data(), 32u), 0);
	EXPECT_FALSE(restarted.open_write("692CDB83.TXZ"));
}

// "upload <file>..." writes each file, named as an upload, to a store on the
// card in order, for test_store.sh. Returns 0 when each is committed.
int main(int argument_count, char** arguments) {
	if(argument_count < 2 || ::strcmp(arguments[1], "upload") != 0) {
		return RUN_ALL_TESTS();
	}
	::mkdir(HXESP_SDK_CARD_ROOT, 0777);
	hxesp_worm_store store;
	if(!store.start()) {
		return 1;
	}
	for(int argument_index = 2; argument_index < argument_count; ++argument_index) {
		const char* const path = arguments[argument_index];
		const char* const slash = ::strrchr(path, '/');
		const char* const name = slash != hxnull ? slash + 1 : path;
		const int descriptor = ::open(path, O_RDONLY);
		if(descriptor < 0 || !store.open_write(name)) {
			return 1;
		}
		const uint32_t count_before = store.record_count();
		uint8_t block[512];
		ssize_t block_size = 0;
		bool written = true;
		while(written && (block_size = ::read(descriptor, block, sizeof block)) > 0) {
			written = store.write(block, static_cast<size_t>(block_size));
		}
		::close(descriptor);
		store.close(written && block_size == 0);
		if(store.record_count() != count_before + 1u) {
			return 1;
		}
	}
	return 0;
}
