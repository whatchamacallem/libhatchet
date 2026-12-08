# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.

file(GLOB HXESP_BOOT_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/loader/*.cpp"
	"${CMAKE_CURRENT_LIST_DIR}/hxesp_sdk/*.cpp")
hxesp_sdk_client(hxesp_boot MEMORY_REGION boot
	SOURCE_FILES ${HXESP_BOOT_SOURCES} ${HXESP_SDK_HATCHET_SOURCES}
	COMPILE_DEFINITIONS
		HX_HARDENING_MODE=HX_HARDENING_MODE_NONE
		HX_MAX_LINE=256
		HX_USE_CONSOLE=0
		HX_USE_FILE_IO=3
		HX_USE_LOGGING=1
		HX_USE_PROFILER=0
		HX_USE_SLAB_ALLOCATOR=0
		HX_USE_STD_LIB=0
		HX_USE_THREADS=0
	REQUIRED_COMPONENTS esp_app_format esp_driver_usb_serial_jtag esp_partition esp_rom
		esp_system freertos log)

esptool_py_flash_to_partition(flash hxesp_boot "${CMAKE_BINARY_DIR}/hxesp_boot.hxb")
add_dependencies(flash hxesp_boot_image)
