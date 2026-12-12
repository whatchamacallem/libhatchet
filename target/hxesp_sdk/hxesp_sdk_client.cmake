# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# Builds the clients of hxesp_sdk. A client is a RAM image without startup code.
# It is linked against the addresses of hxesp_sdk.elf, the way ESP-IDF links
# against the mask ROM. hxesp_boot is the client in the hxesp_boot slot and
# launches the others. Included after project(hxesp_sdk).

idf_build_get_property(HXESP_SDK_PYTHON PYTHON)
set(HXESP_SDK_EXPORTS_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/hxesp_sdk_exports.py")
set(HXESP_SDK_EXPORTS_LIST "${CMAKE_CURRENT_LIST_DIR}/main/hxesp_sdk_exports.txt")
set(HXESP_BOOT_IMAGE_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/../hxesp_boot/server/hxesp_boot_image.py")

# Each client compiles libhatchet with its own settings.
file(GLOB HXESP_SDK_HATCHET_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_LIST_DIR}/../../src/*.cpp")

# The MEMORY regions of the clients and a PROVIDE for each symbol of hxesp_sdk
# that hxesp_sdk_exports.txt lists. A client can call nothing else.
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/hxesp_sdk.exports.ld"
	COMMAND "${HXESP_SDK_PYTHON}" -I "${HXESP_SDK_EXPORTS_SCRIPT}" exports
		--boot-size ${HXESP_SDK_BOOT_SIZE} "$<TARGET_FILE:hxesp_sdk.elf>"
		"${HXESP_SDK_EXPORTS_LIST}" "${CMAKE_BINARY_DIR}/hxesp_sdk.exports.ld"
	DEPENDS hxesp_sdk.elf "${HXESP_SDK_EXPORTS_SCRIPT}" "${HXESP_SDK_EXPORTS_LIST}"
	VERBATIM)
add_custom_target(hxesp_sdk_exports DEPENDS "${CMAKE_BINARY_DIR}/hxesp_sdk.exports.ld")

# hxesp_sdk_client(<name> MEMORY_REGION <image|boot> SOURCE_FILES <file>...
#	[INCLUDE_DIRECTORIES <directory>...] [COMPILE_DEFINITIONS <definition>...]
#	REQUIRED_COMPONENTS <component>...)
#
# Builds <name>.elf to run from the region hxesp_sdk_<region>, then checks it
# and builds <name>.hxb with the target <name>_image. The components only add
# their include directories and definitions.
function(hxesp_sdk_client HXESP_SDK_CLIENT_NAME)
	cmake_parse_arguments(PARSE_ARGV 1 HXESP_SDK_CLIENT "" "MEMORY_REGION"
		"SOURCE_FILES;INCLUDE_DIRECTORIES;COMPILE_DEFINITIONS;REQUIRED_COMPONENTS")

	# A component gets the build properties from directory scoped commands and
	# the components every component requires.
	foreach(HXESP_SDK_BUILD_PROPERTY COMPILE_OPTIONS C_COMPILE_OPTIONS CXX_COMPILE_OPTIONS
			ASM_COMPILE_OPTIONS COMPILE_DEFINITIONS INCLUDE_DIRECTORIES)
		idf_build_get_property(HXESP_SDK_IDF_${HXESP_SDK_BUILD_PROPERTY} ${HXESP_SDK_BUILD_PROPERTY}
			GENERATOR_EXPRESSION)
	endforeach()
	idf_build_get_property(HXESP_SDK_CLIENT_COMPONENTS __COMPONENT_REQUIRES_COMMON)
	list(APPEND HXESP_SDK_CLIENT_COMPONENTS ${HXESP_SDK_CLIENT_REQUIRED_COMPONENTS})
	list(TRANSFORM HXESP_SDK_CLIENT_COMPONENTS REPLACE "(.+)" "$<COMPILE_ONLY:idf::\\1>")

	# PUBLIC passes this on to the executable.
	add_library(${HXESP_SDK_CLIENT_NAME}_library STATIC ${HXESP_SDK_CLIENT_SOURCE_FILES})
	target_include_directories(${HXESP_SDK_CLIENT_NAME}_library PUBLIC
		"${HXESP_SDK_IDF_INCLUDE_DIRECTORIES}"
		"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/main"
		"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../hxesp_boot/loader"
		"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../include"
		${HXESP_SDK_CLIENT_INCLUDE_DIRECTORIES})
	target_compile_definitions(${HXESP_SDK_CLIENT_NAME}_library PUBLIC
		"${HXESP_SDK_IDF_COMPILE_DEFINITIONS}" ${HXESP_SDK_CLIENT_COMPILE_DEFINITIONS})
	target_compile_options(${HXESP_SDK_CLIENT_NAME}_library PUBLIC
		"${HXESP_SDK_IDF_COMPILE_OPTIONS}"
		"$<$<COMPILE_LANGUAGE:C>:${HXESP_SDK_IDF_C_COMPILE_OPTIONS}>"
		"$<$<COMPILE_LANGUAGE:CXX>:${HXESP_SDK_IDF_CXX_COMPILE_OPTIONS}>"
		"$<$<COMPILE_LANGUAGE:ASM>:${HXESP_SDK_IDF_ASM_COMPILE_OPTIONS}>"
		"$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti;-nostdinc++>")
	target_link_libraries(${HXESP_SDK_CLIENT_NAME}_library PUBLIC ${HXESP_SDK_CLIENT_COMPONENTS})

	file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/${HXESP_SDK_CLIENT_NAME}.region.ld" CONTENT
		"REGION_ALIAS(\"hxesp_sdk_client\", hxesp_sdk_${HXESP_SDK_CLIENT_MEMORY_REGION});\n")
	set(HXESP_SDK_CLIENT_SCRIPTS "${CMAKE_BINARY_DIR}/hxesp_sdk.exports.ld"
		"${CMAKE_BINARY_DIR}/${HXESP_SDK_CLIENT_NAME}.region.ld"
		"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/hxesp_sdk_client.ld")
	add_executable(${HXESP_SDK_CLIENT_NAME}.elf
		"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/hxesp_sdk_client.cpp")
	add_dependencies(${HXESP_SDK_CLIENT_NAME}.elf hxesp_sdk_exports)
	set_property(TARGET ${HXESP_SDK_CLIENT_NAME}.elf APPEND PROPERTY LINK_DEPENDS
		${HXESP_SDK_CLIENT_SCRIPTS})
	# The global ldflags have -nostartfiles. A -T that the driver sees stops
	# picolibc.specs from adding picolibc.ld. gp keeps hxesp_sdk's
	# __global_pointer$, which is not exported. An unresolved symbol fails the
	# link, because ld without --gc-sections would leave a call to it jumping to
	# address 0 and drop it from the symbol table that the check reads.
	list(TRANSFORM HXESP_SDK_CLIENT_SCRIPTS PREPEND "-T")
	target_link_options(${HXESP_SDK_CLIENT_NAME}.elf PRIVATE -nostdlib ${HXESP_SDK_CLIENT_SCRIPTS}
		-Wl,--gc-sections -Wl,--no-relax-gp -Wl,--no-warn-rwx-segments
		"-Wl,-Map=${CMAKE_BINARY_DIR}/${HXESP_SDK_CLIENT_NAME}.map")
	# The whole archive, so every .init_array is linked.
	target_link_libraries(${HXESP_SDK_CLIENT_NAME}.elf PRIVATE
		-Wl,--whole-archive ${HXESP_SDK_CLIENT_NAME}_library -Wl,--no-whole-archive -lgcc)

	# hxesp_sdk.bin is made with .bin_timestamp, its only declared output.
	add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/${HXESP_SDK_CLIENT_NAME}.hxb"
		COMMAND "${HXESP_SDK_PYTHON}" -I "${HXESP_SDK_EXPORTS_SCRIPT}" check
			"$<TARGET_FILE:hxesp_sdk.elf>" "$<TARGET_FILE:${HXESP_SDK_CLIENT_NAME}.elf>"
		COMMAND "${HXESP_SDK_PYTHON}" -I "${HXESP_BOOT_IMAGE_SCRIPT}" --target ${IDF_TARGET}
			--hxesp-sdk "${CMAKE_BINARY_DIR}/hxesp_sdk.bin"
			"$<TARGET_FILE:${HXESP_SDK_CLIENT_NAME}.elf>"
			"${CMAKE_BINARY_DIR}/${HXESP_SDK_CLIENT_NAME}.hxb"
		DEPENDS ${HXESP_SDK_CLIENT_NAME}.elf hxesp_sdk.elf "${CMAKE_BINARY_DIR}/.bin_timestamp"
			gen_hxesp_sdk_binary "${HXESP_SDK_EXPORTS_SCRIPT}" "${HXESP_BOOT_IMAGE_SCRIPT}"
		VERBATIM)
	add_custom_target(${HXESP_SDK_CLIENT_NAME}_image ALL
		DEPENDS "${CMAKE_BINARY_DIR}/${HXESP_SDK_CLIENT_NAME}.hxb")
endfunction()
