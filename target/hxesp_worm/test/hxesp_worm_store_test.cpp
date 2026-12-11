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

constexpr size_t c_path_size = 64u;

void card_path(const char* name, char (&path)[c_path_size]) {
	::snprintf(path, sizeof path, "%s/%s", HXESP_SDK_CARD_ROOT, name);
}

// Empties the card directory. Test code only. The store cannot do this.
void card_clear(void) {
	::mkdir(HXESP_SDK_CARD_ROOT, 0777);
	DIR* const directory = ::opendir(HXESP_SDK_CARD_ROOT);
	hxassert_hard(directory != hxnull, "opendir");
	for(dirent* entry = ::readdir(directory); entry != hxnull; entry = ::readdir(directory)) {
		if(entry->d_name[0] == '.') {
			continue;
		}
		char path[c_path_size];
		card_path(entry->d_name, path);
		::unlink(path);
	}
	::closedir(directory);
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

// Writes `size` bytes of a pattern seeded by `seed` as `name` and commits it.
bool store_put(hxesp_worm_store& store, const char* name, size_t size, uint8_t seed) {
	if(!store.open_write(name)) {
		return false;
	}
	uint8_t block[512];
	size_t written = 0u;
	bool result = true;
	while(written < size) {
		const size_t part = size - written < sizeof block ? size - written : sizeof block;
		for(size_t byte_index = 0u; byte_index < part; ++byte_index) {
			block[byte_index] = static_cast<uint8_t>(seed + (written + byte_index) * 7u);
		}
		if(!store.write(block, part)) {
			result = false;
			break;
		}
		written += part;
	}
	store.close(result);
	return result;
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
			if(block[byte_index]
					!= static_cast<uint8_t>(seed + (read_size + static_cast<size_t>(byte_index)) * 7u)) {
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

void hex(const hxesp_worm_sha256_digest& digest, char (&text)[65]) {
	for(hxsize_t byte_index = 0; byte_index < c_hxesp_worm_sha256_size; ++byte_index) {
		::snprintf(text + byte_index * 2, 3, "%02x", static_cast<unsigned int>(digest[byte_index]));
	}
}

// A fresh card with three committed files.
void card_three(hxesp_worm_store& store) {
	card_clear();
	hxassert_hard(store.start(), "start");
	hxassert_hard(store_put(store, "one.bin", 1000u, 1u), "one");
	hxassert_hard(store_put(store, "two.bin", 0u, 2u), "two");
	hxassert_hard(store_put(store, "three.bin", 1536u, 3u), "three");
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
		::snprintf(name, sizeof name, "file%u.bin", static_cast<unsigned int>(size_index));
		EXPECT_TRUE(store_put(store, name, sizes[size_index], static_cast<uint8_t>(size_index)));
		EXPECT_EQ(card_size(name), static_cast<long>(sizes[size_index]));
	}
	EXPECT_EQ(store.record_count(), static_cast<uint32_t>(hxsize(sizes)));
	for(hxsize_t size_index = 0; size_index < hxsize(sizes); ++size_index) {
		::snprintf(name, sizeof name, "file%u.bin", static_cast<unsigned int>(size_index));
		EXPECT_TRUE(store_matches(store, name, sizes[size_index], static_cast<uint8_t>(size_index)));
	}
	EXPECT_TRUE(card_exists("+00000007"));
	EXPECT_FALSE(card_exists("+00000008"));

	// A second store finds the same records and chain.
	hxesp_worm_store restarted;
	ASSERT_TRUE(restarted.start());
	EXPECT_EQ(restarted.record_count(), store.record_count());
	EXPECT_EQ(::memcmp(restarted.chain().data(), store.chain().data(), 32u), 0);
	EXPECT_TRUE(store_put(restarted, "after.bin", 10u, 9u));
	EXPECT_EQ(restarted.record_count(), 8u);
	EXPECT_NE(::memcmp(restarted.chain().data(), store.chain().data(), 32u), 0);
	const hxesp_worm_store_summary summary = restarted.summary();
	EXPECT_EQ(summary.record_count, 8u);
	EXPECT_TRUE(summary.writable);
	EXPECT_EQ(summary.chain_prefix, (static_cast<uint32_t>(restarted.chain()[0]) << 24)
		| (static_cast<uint32_t>(restarted.chain()[1]) << 16)
		| (static_cast<uint32_t>(restarted.chain()[2]) << 8)
		| static_cast<uint32_t>(restarted.chain()[3]));
}

TEST(hxesp_worm_store, no_overwrite) {
	hxesp_worm_store store;
	card_three(store);
	const long record_size = card_size("+00000003");
	EXPECT_FALSE(store.open_write("one.bin"));
	EXPECT_FALSE(store.open_write("three.bin"));
	EXPECT_TRUE(store_matches(store, "one.bin", 1000u, 1u));
	EXPECT_TRUE(store_matches(store, "three.bin", 1536u, 3u));
	EXPECT_EQ(store.record_count(), 3u);
	EXPECT_EQ(card_size("+00000003"), record_size);

	// Records can be read and never written.
	EXPECT_TRUE(store.open_read("+00000001"));
	store.close(false);
	EXPECT_FALSE(store.open_write("+00000001"));
	EXPECT_FALSE(store.open_write("+00000004"));
	EXPECT_FALSE(store.open_write("x+y"));
	EXPECT_EQ(store.record_count(), 3u);
}

TEST(hxesp_worm_store, names) {
	const char* const invalid_names[] = {
		"", ".", "..", "../x", "a/b", "/a", "a\\b", ".x", "x.", "+1", "a b", "a:b", "a*b",
		"-x", "_x", "123456789012345678901", "a\nb"
	};
	card_clear();
	hxesp_worm_store store;
	ASSERT_TRUE(store.start());
	for(hxsize_t name_index = 0; name_index < hxsize(invalid_names); ++name_index) {
		EXPECT_FALSE(hxesp_worm_store::user_name_valid(invalid_names[name_index]));
		EXPECT_FALSE(store.open_write(invalid_names[name_index]));
	}
	EXPECT_FALSE(store.open_write(hxnull));
	EXPECT_FALSE(store.open_read(hxnull));
	EXPECT_FALSE(store.open_read("../hxesp_worm_store_test"));
	EXPECT_FALSE(store.open_read("."));

	const char* const valid_names[] = { "a", "A-b_c.d", "x.tar.gz", "12345678901234567890" };
	for(hxsize_t name_index = 0; name_index < hxsize(valid_names); ++name_index) {
		EXPECT_TRUE(hxesp_worm_store::user_name_valid(valid_names[name_index]));
		EXPECT_TRUE(store_put(store, valid_names[name_index], 3u, 0u));
	}
	EXPECT_EQ(store.record_count(), static_cast<uint32_t>(hxsize(valid_names)));
}

// A write that does not finish is kept and not committed, and its name is
// taken.
TEST(hxesp_worm_store, aborted_write) {
	hxesp_worm_store store;
	card_three(store);
	ASSERT_TRUE(store.open_write("partial.bin"));
	EXPECT_FALSE(store.open_write("other.bin"));
	EXPECT_FALSE(store.open_read("one.bin"));
	uint8_t bytes[700];
	::memset(bytes, 0x5a, sizeof bytes);
	EXPECT_TRUE(store.write(bytes, sizeof bytes));
	EXPECT_EQ(store.read(bytes, sizeof bytes), -1);
	store.close(false);
	EXPECT_EQ(store.record_count(), 3u);
	EXPECT_FALSE(card_exists("+00000004"));
	EXPECT_EQ(card_size("partial.bin"), 700l);
	EXPECT_FALSE(store.open_write("partial.bin"));
	EXPECT_EQ(card_size("partial.bin"), 700l);

	// The store still takes writes, and a restart agrees.
	EXPECT_TRUE(store_put(store, "four.bin", 4u, 4u));
	EXPECT_EQ(store.record_count(), 4u);
	hxesp_worm_store restarted;
	EXPECT_TRUE(restarted.start());
	EXPECT_EQ(restarted.record_count(), 4u);
}

// A write past the free space less the reserve fails, is kept and is not
// committed, even when the transfer then reports that it finished.
TEST(hxesp_worm_store, reserve) {
	card_clear();
	uint64_t free_bytes = 0u;
	ASSERT_TRUE(hxesp_sdk_card_free(&free_bytes));
	ASSERT_TRUE(free_bytes > 1u << 20);
	hxesp_worm_store store(free_bytes - (64u << 10));
	ASSERT_TRUE(store.start());
	ASSERT_TRUE(store.open_write("big.bin"));
	uint8_t block[4096];
	::memset(block, 0xa5, sizeof block);
	size_t written = 0u;
	while(written < (1u << 20) && store.write(block, sizeof block)) {
		written += sizeof block;
	}
	EXPECT_TRUE(written < (1u << 20));
	EXPECT_FALSE(store.write(block, 1u));
	store.close(true);
	EXPECT_EQ(store.record_count(), 0u);
	EXPECT_FALSE(card_exists("+00000001"));
	EXPECT_EQ(card_size("big.bin"), static_cast<long>(written));

	// No write starts with no room past the reserve.
	hxesp_worm_store full(free_bytes + (1u << 30));
	ASSERT_TRUE(full.start());
	EXPECT_FALSE(full.open_write("small.bin"));
	EXPECT_FALSE(card_exists("small.bin"));
}

// Each change to the card fails the start. Reads still work and writes do not.
TEST(hxesp_worm_store, tampering) {
	struct tamper_case {
		const char* name;
		void (*tamper)(void);
	};
	const tamper_case tamper_cases[] = {
		{ "record byte", [] { card_flip("+00000002", 40); } },
		{ "record newline", [] { card_flip("+00000001", card_size("+00000001") - 1); } },
		{ "record truncated", [] { card_truncate("+00000002", 50); } },
		{ "record emptied", [] { card_truncate("+00000001", 0); } },
		{ "middle record deleted", [] { card_unlink("+00000002"); } },
		{ "first record deleted", [] { card_unlink("+00000001"); } },
		{ "file deleted", [] { card_unlink("two.bin"); } },
	};
	for(hxsize_t case_index = 0; case_index < hxsize(tamper_cases); ++case_index) {
		hxesp_worm_store store;
		card_three(store);
		tamper_cases[case_index].tamper();
		hxesp_worm_store restarted;
		EXPECT_FALSE(restarted.start());
		EXPECT_FALSE(restarted.writable());
		EXPECT_FALSE(restarted.summary().writable);
		EXPECT_FALSE(restarted.open_write("five.bin"));
		EXPECT_FALSE(card_exists("five.bin"));
		EXPECT_TRUE(store_matches(restarted, "one.bin", 1000u, 1u));
		hxwarn(!restarted.writable(), "not detected: %s", tamper_cases[case_index].name);
	}
}

// A record that names a different file, made by someone who can write the
// card, is caught because the chain no longer matches.
TEST(hxesp_worm_store, forged_record) {
	hxesp_worm_store store;
	card_three(store);
	char path[c_path_size];
	card_path("+00000002", path);
	const int descriptor = ::open(path, O_RDWR);
	ASSERT_TRUE(descriptor >= 0);
	char record[256];
	const ssize_t record_size = ::read(descriptor, record, sizeof record);
	ASSERT_TRUE(record_size > 30);
	char* const name = ::strstr(record, " two.bin ");
	ASSERT_TRUE(name != hxnull);
	name[1] = 'T';
	ASSERT_TRUE(::pwrite(descriptor, record, static_cast<size_t>(record_size), 0) == record_size);
	::close(descriptor);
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
	card_unlink("+00000003");
	hxesp_worm_store restarted;
	EXPECT_TRUE(restarted.start());
	EXPECT_EQ(restarted.record_count(), 2u);
	EXPECT_NE(::memcmp(restarted.chain().data(), chain.data(), 32u), 0);
	EXPECT_FALSE(restarted.open_write("three.bin"));
}

int main(void) {
	return RUN_ALL_TESTS();
}
