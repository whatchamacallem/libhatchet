# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# The ESP-IDF project of hxesp_sdk, the factory app that holds ESP-IDF, and of
# hxesp_boot and hxesp_worm, the RAM images that run on it. The target flash
# writes hxesp_sdk and hxesp_boot. The target gold-flash writes hxesp_worm to
# the gold slot.

cmake_minimum_required(VERSION 3.27)

# The client region R and hxesp_boot's slice B at its top.
set(HXESP_SDK_CLIENT_REGION_SIZE 0x40000)
set(HXESP_SDK_BOOT_SIZE 0x2000)

set(SDKCONFIG "${CMAKE_BINARY_DIR}/sdkconfig")
# esp_netif's bridge glue, which CONFIG_ESP_NETIF_BRIDGE_EN turns on, includes
# esp_eth.
set(COMPONENTS main esp_eth)

# A card larger than 32 GB comes formatted exFAT, which the ffconf.h of
# ESP-IDF's fatfs leaves out. A copy with exFAT overrides that component.
set(HXESP_SDK_IDF_FATFS_DIRECTORY "$ENV{IDF_PATH}/components/fatfs")
set(HXESP_SDK_FATFS_DIRECTORY "${CMAKE_BINARY_DIR}/components/fatfs")
file(COPY "${HXESP_SDK_IDF_FATFS_DIRECTORY}" DESTINATION "${CMAKE_BINARY_DIR}/components"
	PATTERN ffconf.h EXCLUDE
	PATTERN host_test EXCLUDE
	PATTERN test_apps EXCLUDE
	PATTERN test_fatfsgen EXCLUDE)
file(READ "${HXESP_SDK_IDF_FATFS_DIRECTORY}/src/ffconf.h" HXESP_SDK_IDF_FATFS_SETTINGS)
string(REPLACE "#define FF_FS_EXFAT\t\t0\n" "#define FF_FS_EXFAT\t\t1\n" HXESP_SDK_FATFS_SETTINGS
	"${HXESP_SDK_IDF_FATFS_SETTINGS}")
if(HXESP_SDK_FATFS_SETTINGS STREQUAL HXESP_SDK_IDF_FATFS_SETTINGS)
	message(FATAL_ERROR "FF_FS_EXFAT not found in ${HXESP_SDK_IDF_FATFS_DIRECTORY}/src/ffconf.h.")
endif()
# Rewritten only when changed, so fatfs is not rebuilt with every configure.
file(WRITE "${CMAKE_BINARY_DIR}/ffconf.h" "${HXESP_SDK_FATFS_SETTINGS}")
configure_file("${CMAKE_BINARY_DIR}/ffconf.h" "${HXESP_SDK_FATFS_DIRECTORY}/src/ffconf.h" COPYONLY)
set(EXTRA_COMPONENT_DIRS "${HXESP_SDK_FATFS_DIRECTORY}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Every component and every client sees R and B.
idf_build_set_property(COMPILE_DEFINITIONS
	"HXESP_SDK_CLIENT_REGION_SIZE=${HXESP_SDK_CLIENT_REGION_SIZE}u" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "HXESP_SDK_BOOT_SIZE=${HXESP_SDK_BOOT_SIZE}u" APPEND)
# For CONFIG_APP_REPRODUCIBLE_BUILD. Its prefix maps leave the build directory,
# where the exFAT copy of fatfs is compiled, in __FILE__. PROJECT_VER would
# come from git describe.
idf_build_set_property(COMPILE_OPTIONS "-fmacro-prefix-map=${CMAKE_BINARY_DIR}=." APPEND)
set(PROJECT_VER 1)
project(hxesp_sdk)

include("${CMAKE_CURRENT_SOURCE_DIR}/hxesp_sdk_client.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/../hxesp_boot/hxesp_sdk.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/../hxesp_worm/hxesp_sdk.cmake")
