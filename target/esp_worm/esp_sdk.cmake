# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# esp_worm on esp_sdk. Its Wi-Fi network, tunnel keys and signing key file may
# be set with -D. Otherwise the network comes from the session directory and
# test keys are made in the key directory for the test to play the host with.
# The test plays the PC host that programs the device and gives it the keys.

set(ESP_WORM_DIRECTORY "${CMAKE_BINARY_DIR}/esp_worm")
cmake_path(SET ESP_WORM_SESSION_DIRECTORY NORMALIZE "${CMAKE_CURRENT_LIST_DIR}/../../tmp/esp_worm")
cmake_path(SET ESP_WORM_KEY_DIRECTORY NORMALIZE "${CMAKE_CURRENT_LIST_DIR}/../../cache/keys")
file(MAKE_DIRECTORY "${ESP_WORM_DIRECTORY}" "${ESP_WORM_SESSION_DIRECTORY}"
	"${ESP_WORM_KEY_DIRECTORY}")

set(ESP_WORM_WIFI_FILE "${ESP_WORM_SESSION_DIRECTORY}/wifi.sh")

# Without the file esp_worm is built without a network and the board is not
# used. Creating the file changes the directory and CMake configures again.
if(NOT EXISTS "${ESP_WORM_WIFI_FILE}")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ESP_WORM_SESSION_DIRECTORY}")
endif()
foreach(ESP_WORM_SETTING ESP_WORM_WIFI_PASSWORD ESP_WORM_WIFI_SSID)
	if(NOT DEFINED ${ESP_WORM_SETTING} AND EXISTS "${ESP_WORM_WIFI_FILE}")
		execute_process(COMMAND sh -c "set -u && . \"$1\" && printf %s \"$${ESP_WORM_SETTING}\""
			sh "${ESP_WORM_WIFI_FILE}" OUTPUT_VARIABLE ${ESP_WORM_SETTING} ERROR_QUIET)
		if(${ESP_WORM_SETTING} STREQUAL "")
			message(FATAL_ERROR "${ESP_WORM_WIFI_FILE} has to declare ESP_WORM_WIFI_SSID and"
				" ESP_WORM_WIFI_PASSWORD, the Wi-Fi network esp_worm joins.")
		endif()
		set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ESP_WORM_WIFI_FILE}")
	endif()
endforeach()

if(NOT DEFINED ESP_WORM_TUNNEL_PEER_KEY OR NOT DEFINED ESP_WORM_TUNNEL_PRIVATE_KEY
		OR NOT DEFINED ESP_WORM_TUNNEL_PRESHARED_KEY)
	find_program(ESP_WORM_WG wg REQUIRED)
	foreach(ESP_WORM_KEY_OWNER host device)
		set(ESP_WORM_KEY_FILE "${ESP_WORM_KEY_DIRECTORY}/${ESP_WORM_KEY_OWNER}")
		if(NOT EXISTS "${ESP_WORM_KEY_FILE}.key")
			execute_process(COMMAND "${ESP_WORM_WG}" genkey OUTPUT_FILE "${ESP_WORM_KEY_FILE}.key"
				COMMAND_ERROR_IS_FATAL ANY)
			file(CHMOD "${ESP_WORM_KEY_FILE}.key" PERMISSIONS OWNER_READ OWNER_WRITE)
			execute_process(COMMAND "${ESP_WORM_WG}" pubkey INPUT_FILE "${ESP_WORM_KEY_FILE}.key"
				OUTPUT_FILE "${ESP_WORM_KEY_FILE}.pub" COMMAND_ERROR_IS_FATAL ANY)
		endif()
	endforeach()
	set(ESP_WORM_KEY_FILE "${ESP_WORM_KEY_DIRECTORY}/preshared.key")
	if(NOT EXISTS "${ESP_WORM_KEY_FILE}")
		execute_process(COMMAND "${ESP_WORM_WG}" genpsk OUTPUT_FILE "${ESP_WORM_KEY_FILE}"
			COMMAND_ERROR_IS_FATAL ANY)
		file(CHMOD "${ESP_WORM_KEY_FILE}" PERMISSIONS OWNER_READ OWNER_WRITE)
	endif()
	file(STRINGS "${ESP_WORM_KEY_DIRECTORY}/host.pub" ESP_WORM_TUNNEL_PEER_KEY)
	file(STRINGS "${ESP_WORM_KEY_DIRECTORY}/device.key" ESP_WORM_TUNNEL_PRIVATE_KEY)
	file(STRINGS "${ESP_WORM_KEY_FILE}" ESP_WORM_TUNNEL_PRESHARED_KEY)
endif()

# The DER public key of the ML-DSA-65 key the host signs its encapsulation keys
# with.
if(NOT DEFINED ESP_WORM_SIGNING_KEY_FILE)
	set(ESP_WORM_SIGNING_KEY_FILE "${ESP_WORM_KEY_DIRECTORY}/host_signing.der")
	if(NOT EXISTS "${ESP_WORM_SIGNING_KEY_FILE}")
		find_program(ESP_WORM_OPENSSL openssl REQUIRED)
		execute_process(COMMAND "${ESP_WORM_OPENSSL}" genpkey -algorithm ML-DSA-65
			-out "${ESP_WORM_KEY_DIRECTORY}/host_signing.pem" COMMAND_ERROR_IS_FATAL ANY)
		execute_process(COMMAND "${ESP_WORM_OPENSSL}" pkey
			-in "${ESP_WORM_KEY_DIRECTORY}/host_signing.pem" -pubout -outform DER
			-out "${ESP_WORM_SIGNING_KEY_FILE}" COMMAND_ERROR_IS_FATAL ANY)
	endif()
endif()

# wireguard-lwip has no CMakeLists.txt. esp-pqc and its liboqs fork, a submodule
# that GitHub's archive leaves out, are not built with theirs. Each SOURCE_SUBDIR
# has none.
set(FETCHCONTENT_BASE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../cache/esp_worm")
include(FetchContent)
FetchContent_Declare(wireguard_lwip
	GIT_REPOSITORY https://github.com/smartalock/wireguard-lwip.git
	GIT_TAG cfba91666590e86bd67842c71cedf9a423be823a)
FetchContent_Declare(esp_pqc
	URL https://github.com/espressif/esp-pqc/archive/37953195672cbc7502b06fc845fc9219627f31fd.tar.gz
	URL_HASH SHA256=a9bf2c522356a066322e52dde4d6540b5437ef90230cad94f3fb8b5aea7af20c
	DOWNLOAD_EXTRACT_TIMESTAMP TRUE
	SOURCE_SUBDIR components/liboqs/ports)
FetchContent_Declare(esp_pqc_liboqs
	URL https://github.com/espressif/liboqs/archive/d9459ff25b8fd6181189ef3ace0e86f206d64dd8.tar.gz
	URL_HASH SHA256=ebf33c2017083f5cee2bb1fb51fcf49fc3f3d09f1f9646a469b3a1387bc7da42
	DOWNLOAD_EXTRACT_TIMESTAMP TRUE
	SOURCE_SUBDIR src/kem/ml_kem/mlkem-native_ml-kem-768_ref)
FetchContent_MakeAvailable(wireguard_lwip esp_pqc esp_pqc_liboqs)
set(ESP_WORM_PQC_PORTS_DIRECTORY "${esp_pqc_SOURCE_DIR}/components/liboqs/ports")

set(ESP_WORM_FONT_FILE "${ESP_WORM_DIRECTORY}/hxfont.raw")
add_custom_command(OUTPUT "${ESP_WORM_FONT_FILE}"
	COMMAND "${ESP_SDK_PYTHON}" -I "${CMAKE_CURRENT_LIST_DIR}/hxfont.py" "${ESP_WORM_FONT_FILE}"
	DEPENDS "${CMAKE_CURRENT_LIST_DIR}/hxfont.py"
	VERBATIM)

file(GLOB ESP_WORM_SOURCES "${CMAKE_CURRENT_LIST_DIR}/*.cpp")
file(GLOB ESP_WORM_WIREGUARD_SOURCES "${wireguard_lwip_SOURCE_DIR}/src/*.c"
	"${wireguard_lwip_SOURCE_DIR}/src/crypto/refc/*.c")
file(GLOB ESP_WORM_PQC_SOURCES
	"${esp_pqc_liboqs_SOURCE_DIR}/src/kem/ml_kem/mlkem-native_ml-kem-768_ref/mlkem/src/*.c"
	"${esp_pqc_liboqs_SOURCE_DIR}/src/sig/ml_dsa/mldsa-native_ml-dsa-65_ref/mldsa/src/*.c")
esp_sdk_client(esp_worm MEMORY_REGION image
	SOURCE_FILES ${ESP_WORM_SOURCES}
		"${CMAKE_CURRENT_LIST_DIR}/../hxboot/esp_sdk/hxboot_port_freertos.cpp"
		${ESP_SDK_HATCHET_SOURCES} ${ESP_WORM_WIREGUARD_SOURCES} ${ESP_WORM_PQC_SOURCES}
		"${ESP_WORM_PQC_PORTS_DIRECTORY}/fips202_kyber.c"
		# ESP-IDF's lwip component leaves out lwIP's TFTP server.
		"$ENV{IDF_PATH}/components/lwip/lwip/src/apps/tftp/tftp.c"
		"${ESP_WORM_FONT_FILE}"
	INCLUDE_DIRECTORIES "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/../../tap_protocol"
		"${wireguard_lwip_SOURCE_DIR}/src" "${ESP_WORM_PQC_PORTS_DIRECTORY}"
	COMPILE_DEFINITIONS
		"ESP_WORM_FONT_FILE=\"${ESP_WORM_FONT_FILE}\""
		"ESP_WORM_SIGNING_KEY_FILE=\"${ESP_WORM_SIGNING_KEY_FILE}\""
		"ESP_WORM_TUNNEL_PEER_KEY=\"${ESP_WORM_TUNNEL_PEER_KEY}\""
		"ESP_WORM_TUNNEL_PRESHARED_KEY=\"${ESP_WORM_TUNNEL_PRESHARED_KEY}\""
		"ESP_WORM_TUNNEL_PRIVATE_KEY=\"${ESP_WORM_TUNNEL_PRIVATE_KEY}\""
		"ESP_WORM_WIFI_PASSWORD=\"${ESP_WORM_WIFI_PASSWORD}\""
		"ESP_WORM_WIFI_SSID=\"${ESP_WORM_WIFI_SSID}\""
		HX_HARDENING_MODE=HX_HARDENING_MODE_NONE
		# libhatchet formats a log line on the stack, which may be lwIP's.
		HX_MAX_LINE=256
		HX_USE_CONSOLE=0
		HX_USE_FILE_IO=2
		HX_USE_LOGGING=1
		HX_USE_PROFILER=0
		HX_USE_SLAB_ALLOCATOR=0
		HX_USE_STD_LIB=0
		# hxboot reports test 1.
		HX_USE_TEST_FRAMEWORK=1
		HX_USE_THREADS=0
	REQUIRED_COMPONENTS esp_driver_gpio esp_driver_sdspi esp_driver_spi
		esp_driver_usb_serial_jtag esp_event esp_hw_support esp_lcd esp_netif esp_wifi fatfs
		freertos lwip)
set_source_files_properties("${wireguard_lwip_SOURCE_DIR}/src/wireguard.c"
	PROPERTIES COMPILE_OPTIONS "-Wno-unterminated-string-initialization")
set_source_files_properties("${wireguard_lwip_SOURCE_DIR}/src/crypto/refc/x25519.c"
	PROPERTIES COMPILE_OPTIONS "-Wno-stringop-overread")
set_source_files_properties(${ESP_WORM_PQC_SOURCES} PROPERTIES COMPILE_DEFINITIONS
	"MLD_CONFIG_FILE=\"esp_worm_pqc_config.h\";MLK_CONFIG_FILE=\"esp_worm_pqc_config.h\"")

# The host's side of a run of esp_worm, which runs the rest of the command.
set(ESP_WORM_HOST_COMMAND bash "${CMAKE_CURRENT_LIST_DIR}/test_esp_worm.sh"
	"${ESP_WORM_KEY_DIRECTORY}" "${ESP_WORM_DIRECTORY}")
if("${ESP_WORM_WIFI_SSID}" STREQUAL "" OR "${ESP_WORM_WIFI_PASSWORD}" STREQUAL "")
	list(PREPEND ESP_WORM_HOST_COMMAND "${CMAKE_COMMAND}" -E env
		"ESP_SDK_UNUSABLE=${ESP_WORM_WIFI_FILE} is missing, so esp_worm has no Wi-Fi network.")
endif()
esp_sdk_program(esp_worm CLIENTS esp_worm
	COMMAND ${ESP_WORM_HOST_COMMAND} ${ESP_SDK_RUN_COMMAND} --serve esp_worm.hxb
		--report "${ESP_WORM_DIRECTORY}/report.txt")

# hxboot's test, which comes after, launches the gold program.
if("${ESP_SDK_GOLD_PROGRAM}" STREQUAL "esp_worm")
	set(ESP_SDK_GOLD_HOST_COMMAND ${ESP_WORM_HOST_COMMAND})
endif()
