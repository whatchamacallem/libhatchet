# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# hxesp_worm on hxesp_sdk. Its Wi-Fi network, tunnel keys and signing key file
# may be set with -D. Otherwise the network comes from ~/wifi.sh and test keys
# are made in the key directory. target/test_esp.sh plays the PC host that
# programs the device and gives it the keys.

set(HXESP_WORM_DIRECTORY "${CMAKE_BINARY_DIR}/hxesp_worm")
cmake_path(SET HXESP_WORM_KEY_DIRECTORY NORMALIZE "${CMAKE_CURRENT_LIST_DIR}/../../cache/keys")
file(MAKE_DIRECTORY "${HXESP_WORM_DIRECTORY}" "${HXESP_WORM_KEY_DIRECTORY}")

set(HXESP_WORM_WIFI_FILE "$ENV{HOME}/wifi.sh")

# Without the file hxesp_worm is built without a network and is not tested.
# Creating the file changes ~ and CMake configures again.
if(NOT EXISTS "${HXESP_WORM_WIFI_FILE}")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "$ENV{HOME}")
endif()
foreach(HXESP_WORM_SETTING WIFI_PASSWORD WIFI_SSID)
	if(NOT DEFINED HXESP_WORM_${HXESP_WORM_SETTING} AND EXISTS "${HXESP_WORM_WIFI_FILE}")
		execute_process(COMMAND sh -c "set -u && . \"$1\" && printf %s \"$${HXESP_WORM_SETTING}\""
			sh "${HXESP_WORM_WIFI_FILE}" OUTPUT_VARIABLE HXESP_WORM_${HXESP_WORM_SETTING}
			ERROR_QUIET)
		if(HXESP_WORM_${HXESP_WORM_SETTING} STREQUAL "")
			message(FATAL_ERROR "${HXESP_WORM_WIFI_FILE} has to set WIFI_SSID and WIFI_PASSWORD."
				" install_deb.sh describes it.")
		endif()
		set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${HXESP_WORM_WIFI_FILE}")
	endif()
endforeach()

if(NOT DEFINED HXESP_WORM_TUNNEL_PEER_KEY OR NOT DEFINED HXESP_WORM_TUNNEL_PRIVATE_KEY
		OR NOT DEFINED HXESP_WORM_TUNNEL_PRESHARED_KEY)
	find_program(HXESP_WORM_WG wg REQUIRED)
	foreach(HXESP_WORM_KEY_OWNER host device)
		set(HXESP_WORM_KEY_FILE "${HXESP_WORM_KEY_DIRECTORY}/${HXESP_WORM_KEY_OWNER}")
		if(NOT EXISTS "${HXESP_WORM_KEY_FILE}.key")
			execute_process(COMMAND "${HXESP_WORM_WG}" genkey
				OUTPUT_FILE "${HXESP_WORM_KEY_FILE}.key" COMMAND_ERROR_IS_FATAL ANY)
			file(CHMOD "${HXESP_WORM_KEY_FILE}.key" PERMISSIONS OWNER_READ OWNER_WRITE)
			execute_process(COMMAND "${HXESP_WORM_WG}" pubkey
				INPUT_FILE "${HXESP_WORM_KEY_FILE}.key" OUTPUT_FILE "${HXESP_WORM_KEY_FILE}.pub"
				COMMAND_ERROR_IS_FATAL ANY)
		endif()
	endforeach()
	set(HXESP_WORM_KEY_FILE "${HXESP_WORM_KEY_DIRECTORY}/preshared.key")
	if(NOT EXISTS "${HXESP_WORM_KEY_FILE}")
		execute_process(COMMAND "${HXESP_WORM_WG}" genpsk OUTPUT_FILE "${HXESP_WORM_KEY_FILE}"
			COMMAND_ERROR_IS_FATAL ANY)
		file(CHMOD "${HXESP_WORM_KEY_FILE}" PERMISSIONS OWNER_READ OWNER_WRITE)
	endif()
	file(STRINGS "${HXESP_WORM_KEY_DIRECTORY}/host.pub" HXESP_WORM_TUNNEL_PEER_KEY)
	file(STRINGS "${HXESP_WORM_KEY_DIRECTORY}/device.key" HXESP_WORM_TUNNEL_PRIVATE_KEY)
	file(STRINGS "${HXESP_WORM_KEY_FILE}" HXESP_WORM_TUNNEL_PRESHARED_KEY)
endif()

# The DER public key of the ML-DSA-65 key the host signs its encapsulation keys
# with.
if(NOT DEFINED HXESP_WORM_SIGNING_KEY_FILE)
	set(HXESP_WORM_SIGNING_KEY_FILE "${HXESP_WORM_KEY_DIRECTORY}/host_signing.der")
	if(NOT EXISTS "${HXESP_WORM_SIGNING_KEY_FILE}")
		find_program(HXESP_WORM_OPENSSL openssl REQUIRED)
		execute_process(COMMAND "${HXESP_WORM_OPENSSL}" genpkey -algorithm ML-DSA-65
			-out "${HXESP_WORM_KEY_DIRECTORY}/host_signing.pem" COMMAND_ERROR_IS_FATAL ANY)
		execute_process(COMMAND "${HXESP_WORM_OPENSSL}" pkey
			-in "${HXESP_WORM_KEY_DIRECTORY}/host_signing.pem" -pubout -outform DER
			-out "${HXESP_WORM_SIGNING_KEY_FILE}" COMMAND_ERROR_IS_FATAL ANY)
	endif()
endif()

include("${CMAKE_CURRENT_LIST_DIR}/hxesp_sources.cmake")
set(HXESP_WORM_PQC_PORTS_DIRECTORY "${esp_pqc_SOURCE_DIR}/components/liboqs/ports")

set(HXESP_WORM_FONT_FILE "${HXESP_WORM_DIRECTORY}/hxesp_font.raw")
add_custom_command(OUTPUT "${HXESP_WORM_FONT_FILE}"
	COMMAND "${HXESP_SDK_PYTHON}" -I "${CMAKE_CURRENT_LIST_DIR}/hxesp_font.py"
		"${HXESP_WORM_FONT_FILE}"
	DEPENDS "${CMAKE_CURRENT_LIST_DIR}/hxesp_font.py"
	VERBATIM)

file(GLOB HXESP_WORM_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/*.cpp")
file(GLOB HXESP_WORM_WIREGUARD_SOURCES "${wireguard_lwip_SOURCE_DIR}/src/*.c"
	"${wireguard_lwip_SOURCE_DIR}/src/crypto/refc/*.c")
file(GLOB HXESP_WORM_PQC_SOURCES
	"${esp_pqc_liboqs_SOURCE_DIR}/src/kem/ml_kem/mlkem-native_ml-kem-768_ref/mlkem/src/*.c"
	"${esp_pqc_liboqs_SOURCE_DIR}/src/sig/ml_dsa/mldsa-native_ml-dsa-65_ref/mldsa/src/*.c")
hxesp_sdk_client(hxesp_worm MEMORY_REGION image
	SOURCE_FILES ${HXESP_WORM_SOURCES}
		"${CMAKE_CURRENT_LIST_DIR}/../hxesp_boot/hxesp_sdk/hxesp_boot_port_freertos.cpp"
		${HXESP_SDK_HATCHET_SOURCES} ${HXESP_WORM_WIREGUARD_SOURCES} ${HXESP_WORM_PQC_SOURCES}
		"${HXESP_WORM_PQC_PORTS_DIRECTORY}/fips202_kyber.c"
		# ESP-IDF's lwip component leaves out lwIP's TFTP server.
		"$ENV{IDF_PATH}/components/lwip/lwip/src/apps/tftp/tftp.c"
		"${HXESP_WORM_FONT_FILE}"
	INCLUDE_DIRECTORIES "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/../../tap_protocol"
		"${wireguard_lwip_SOURCE_DIR}/src" "${HXESP_WORM_PQC_PORTS_DIRECTORY}"
	COMPILE_DEFINITIONS
		"HXESP_WORM_FONT_FILE=\"${HXESP_WORM_FONT_FILE}\""
		"HXESP_WORM_SIGNING_KEY_FILE=\"${HXESP_WORM_SIGNING_KEY_FILE}\""
		"HXESP_WORM_TUNNEL_PEER_KEY=\"${HXESP_WORM_TUNNEL_PEER_KEY}\""
		"HXESP_WORM_TUNNEL_PRESHARED_KEY=\"${HXESP_WORM_TUNNEL_PRESHARED_KEY}\""
		"HXESP_WORM_TUNNEL_PRIVATE_KEY=\"${HXESP_WORM_TUNNEL_PRIVATE_KEY}\""
		"HXESP_WORM_WIFI_PASSWORD=\"${HXESP_WORM_WIFI_PASSWORD}\""
		"HXESP_WORM_WIFI_SSID=\"${HXESP_WORM_WIFI_SSID}\""
		HX_HARDENING_MODE=HX_HARDENING_MODE_NONE
		# libhatchet formats a log line on the stack, which may be lwIP's.
		HX_MAX_LINE=256
		HX_USE_CONSOLE=0
		# The store is the only way to the card. libhatchet logs to stdout.
		HX_USE_FILE_IO=0
		HX_USE_LOGGING=1
		HX_USE_PROFILER=0
		HX_USE_SLAB_ALLOCATOR=0
		HX_USE_STD_LIB=0
		# hxesp_boot reports test 1.
		HX_USE_TEST_FRAMEWORK=1
		HX_USE_THREADS=0
	REQUIRED_COMPONENTS esp_driver_gpio esp_driver_sdspi esp_driver_spi
		esp_driver_usb_serial_jtag esp_event esp_hw_support esp_lcd esp_netif esp_wifi fatfs
		freertos lwip)
set_source_files_properties("${wireguard_lwip_SOURCE_DIR}/src/wireguard.c"
	PROPERTIES COMPILE_OPTIONS "-Wno-unterminated-string-initialization")
set_source_files_properties("${wireguard_lwip_SOURCE_DIR}/src/crypto/refc/x25519.c"
	PROPERTIES COMPILE_OPTIONS "-Wno-stringop-overread")
set_source_files_properties(${HXESP_WORM_PQC_SOURCES} PROPERTIES COMPILE_DEFINITIONS
	"MLD_CONFIG_FILE=\"hxesp_worm_pqc_config.h\";MLK_CONFIG_FILE=\"hxesp_worm_pqc_config.h\"")

esptool_py_custom_target(gold-flash gold hxesp_worm_image)
esptool_py_flash_to_partition(gold-flash gold "${CMAKE_BINARY_DIR}/hxesp_worm.hxb")
