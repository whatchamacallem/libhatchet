// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

#include "hxesp_sdk_card.hpp"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"
#include "ff.h"
#include "sdmmc_cmd.h"

// It uses the types of ff.h without including it.
#include "diskio_sdmmc.h"

namespace {

// The mounted card, set once by hxesp_sdk_card_mount.
sdmmc_card_t* s_card = nullptr;

// The root, a '/', the name and its NUL.
constexpr size_t c_hxesp_sdk_card_path_size
	= sizeof HXESP_SDK_CARD_ROOT + 1u + HXESP_SDK_CARD_NAME_MAX + 1u;

bool hxesp_sdk_card_character_valid(char name_character) {
	return (name_character >= 'A' && name_character <= 'Z')
		|| (name_character >= 'a' && name_character <= 'z')
		|| (name_character >= '0' && name_character <= '9')
		|| name_character == '.' || name_character == '_' || name_character == '-'
		|| name_character == '+';
}

// Writes the path of `name` to `path`. Returns false with errno set when the
// name is not taken.
bool hxesp_sdk_card_path(const char* name, char (&path)[c_hxesp_sdk_card_path_size]) {
	if(!hxesp_sdk_card_name_valid(name)) {
		errno = EINVAL;
		return false;
	}
	const int path_length = ::snprintf(path, sizeof path, HXESP_SDK_CARD_ROOT "/%s", name);
	// A valid name fits.
	return path_length > 0 && static_cast<size_t>(path_length) < sizeof path;
}

} // namespace

extern "C" {

bool hxesp_sdk_card_name_valid(const char* name) {
	if(name == nullptr) {
		return false;
	}
	// Each part, before and after a '/', is not empty and does not start with
	// '.'. There is at most one '/'.
	bool part_start = true;
	size_t slash_count = 0u;
	size_t name_length = 0u;
	for(; name[name_length] != '\0'; ++name_length) {
		const char name_character = name[name_length];
		if(name_length == HXESP_SDK_CARD_NAME_MAX) {
			return false;
		}
		if(name_character == '/') {
			if(part_start || ++slash_count > 1u) {
				return false;
			}
			part_start = true;
			continue;
		}
		if(!hxesp_sdk_card_character_valid(name_character)
				|| (part_start && name_character == '.')) {
			return false;
		}
		part_start = false;
	}
	return !part_start;
}

int hxesp_sdk_card_mkdir(const char* name) {
	char path[c_hxesp_sdk_card_path_size];
	if(name == nullptr || ::strchr(name, '/') != nullptr || !hxesp_sdk_card_path(name, path)) {
		errno = EINVAL;
		return -1;
	}
	// FatFs's f_mkdir fails with FR_EXIST, EEXIST here, on a name that exists.
	return ::mkdir(path, 0777);
}

int hxesp_sdk_card_create(const char* name) {
	char path[c_hxesp_sdk_card_path_size];
	if(!hxesp_sdk_card_path(name, path)) {
		return -1;
	}
	// ESP-IDF's FAT driver opens O_CREAT | O_EXCL with FA_CREATE_NEW, which fails
	// on a name that exists. No flag here truncates or appends.
	return ::open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
}

int hxesp_sdk_card_open(const char* name) {
	char path[c_hxesp_sdk_card_path_size];
	if(!hxesp_sdk_card_path(name, path)) {
		return -1;
	}
	// FatFs refuses to write a file opened with FA_READ alone.
	return ::open(path, O_RDONLY);
}

bool hxesp_sdk_card_mount(int select_pin, int file_count) {
	const sdmmc_host_t host_settings = SDSPI_HOST_DEFAULT();
	sdspi_device_config_t device_settings = SDSPI_DEVICE_CONFIG_DEFAULT();
	device_settings.gpio_cs = static_cast<gpio_num_t>(select_pin);

	esp_vfs_fat_mount_config_t mount_settings = VFS_FAT_MOUNT_DEFAULT_CONFIG();
	mount_settings.max_files = file_count;
	// Formatting erases every file. A card that does not mount is taken out and
	// looked at, not wiped.
	mount_settings.format_if_mount_failed = false;

	sdmmc_card_t* mounted_card = nullptr;
	if(esp_vfs_fat_sdspi_mount(HXESP_SDK_CARD_ROOT, &host_settings, &device_settings,
			&mount_settings, &mounted_card) != ESP_OK) {
		return false;
	}
	s_card = mounted_card;
	return true;
}

bool hxesp_sdk_card_free(uint64_t* free_bytes) {
	uint64_t total_bytes = 0u;
	return esp_vfs_fat_info(HXESP_SDK_CARD_ROOT, &total_bytes, free_bytes) == ESP_OK;
}

bool hxesp_sdk_card_file_size_max(uint64_t* size_bytes) {
	if(size_bytes == nullptr || s_card == nullptr) {
		return false;
	}
	const char drive[] = { static_cast<char>('0' + ff_diskio_get_pdrv_card(s_card)), ':', '\0' };
	FATFS* file_system = nullptr;
	DWORD free_clusters = 0u;
	if(f_getfree(drive, &free_clusters, &file_system) != FR_OK) {
		return false;
	}
	// FAT keeps a file's size in 32 bits and exFAT in 64.
	*size_bytes = file_system->fs_type == FS_EXFAT ? UINT64_MAX : 0xffffffffu;
	return true;
}

} // extern "C"
