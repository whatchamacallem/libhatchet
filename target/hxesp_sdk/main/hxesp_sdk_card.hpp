#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The TF card as hxesp_sdk exports it to its clients. A client can create a new
// file and write it from its start, create a folder in the card's root, and read
// a file. It cannot delete, rename, truncate, append to, seek in or reopen for
// writing any file, remove any folder, or list a folder, and it gets no raw
// access to the card. hxesp_sdk_exports.py fails a client that links any other
// part of hxesp_sdk's file system or SD driver.
//
// Each file is named relative to the card's root directory, as a name or as a
// folder's name, '/' and a name. A name is 1 or more of A-Z, a-z, 0-9, '.', '_',
// '-' and '+' and does not start with '.'. The whole is at most
// HXESP_SDK_CARD_NAME_MAX. So it names no parent directory, drive or device,
// and reaches at most one folder down.
//
// This bounds what a client's code can do with the card. It is not a boundary
// against code that a client lets an attacker run, which shares hxesp_sdk's
// address space and privilege.

#include <stddef.h>
#include <stdint.h>

#if !defined HXESP_SDK_CARD_ROOT
#define HXESP_SDK_CARD_ROOT "/sdcard"
#endif

#if !defined HXESP_SDK_CARD_NAME_MAX
#define HXESP_SDK_CARD_NAME_MAX 32
#endif

extern "C" {

// Returns whether hxesp_sdk takes `name_` as a file name.
bool hxesp_sdk_card_name_valid(const char* name_);

// Creates folder `name_`, a name with no '/', in the card's root. Returns 0, or
// -1 with errno set. EEXIST means the name is taken.
int hxesp_sdk_card_mkdir(const char* name_);

// Mounts the card's FAT file system at HXESP_SDK_CARD_ROOT. The client
// initializes the SPI bus, which it may share. A card that does not mount is
// never formatted. Returns false on failure. Called once.
bool hxesp_sdk_card_mount(int select_pin_, int file_count_);

// Creates file `name_`, which must not exist, for writing from its start.
// Returns a descriptor for write and close, or -1 with errno set. EEXIST means
// the name is taken, even by a file that was never finished.
int hxesp_sdk_card_create(const char* name_);

// Opens file `name_` for reading. Returns a descriptor for read and close, or
// -1 with errno set.
int hxesp_sdk_card_open(const char* name_);

// Sets `free_bytes_` to the card's free space. Returns false on failure.
bool hxesp_sdk_card_free(uint64_t* free_bytes_);

// Sets `size_bytes_` to the size of the largest file the card's file system
// holds: 4 GiB less one byte on FAT, and the most a uint64_t holds on exFAT.
// Returns false on failure.
bool hxesp_sdk_card_file_size_max(uint64_t* size_bytes_);

} // extern "C"
