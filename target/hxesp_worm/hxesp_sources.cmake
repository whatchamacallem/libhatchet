# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# Downloads the source of hxesp_worm's libraries to ~/esp_src if it is missing.
# test_msvc_wslc.ps1 includes this when it builds the --sdks image.
#
# wireguard-lwip has no CMakeLists.txt. esp-pqc and its liboqs fork, a submodule
# that GitHub's archive leaves out, are not built with theirs. Each SOURCE_SUBDIR
# has none.

set(FETCHCONTENT_BASE_DIR "$ENV{HOME}/esp_src")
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
