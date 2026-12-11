// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.
//
// Without ESP_PLATFORM this builds for the host tests of hxesp_worm, with the
// card's root as a directory and no mount.

#include "hxesp_sdk_card.hpp"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#if defined ESP_PLATFORM
#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#else
#include <sys/statvfs.h>
#endif

namespace {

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
	if(name == nullptr || name[0] == '\0' || name[0] == '.') {
		return false;
	}
	size_t name_length = 0u;
	for(; name[name_length] != '\0'; ++name_length) {
		if(name_length == HXESP_SDK_CARD_NAME_MAX
				|| !hxesp_sdk_card_character_valid(name[name_length])) {
			return false;
		}
	}
	return true;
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

#if defined ESP_PLATFORM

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
	return esp_vfs_fat_sdspi_mount(HXESP_SDK_CARD_ROOT, &host_settings, &device_settings,
		&mount_settings, &mounted_card) == ESP_OK;
}

bool hxesp_sdk_card_free(uint64_t* free_bytes) {
	uint64_t total_bytes = 0u;
	return esp_vfs_fat_info(HXESP_SDK_CARD_ROOT, &total_bytes, free_bytes) == ESP_OK;
}

#else

bool hxesp_sdk_card_mount(int, int) {
	return true;
}

bool hxesp_sdk_card_free(uint64_t* free_bytes) {
	struct statvfs card_status;
	if(::statvfs(HXESP_SDK_CARD_ROOT, &card_status) != 0) {
		return false;
	}
	*free_bytes = static_cast<uint64_t>(card_status.f_bavail) * card_status.f_frsize;
	return true;
}

#endif

} // extern "C"
