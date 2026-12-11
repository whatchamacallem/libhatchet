#!/bin/sh
# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# Builds the target directory's Meson project, which uses libhatchet as a
# subproject, with clang and gcc, with and without the hx module, and runs it.
# hxtap_consumer.py consumes its Test Anything Protocol (TAP) report.
#
# usage: test_target.sh [--verbose]

trap 'trap "" INT PIPE TERM; pkill -P $$; wait; exit 1' INT PIPE TERM
set -eu

cd "$(dirname "$(readlink -f "$0")")"

export POSIXLY_CORRECT=1

HX_JOBS_="${HX_MAX_JOBS:-$(getconf _NPROCESSORS_ONLN)}"

# Builds with the C library headers only and no C++ standard library.
HX_C_FLAGS_="-DHX_HARDENING_MODE=HX_HARDENING_MODE_DEBUG -ggdb3"
HX_CPP_FLAGS_="$HX_C_FLAGS_ -DHX_USE_STD_LIB=0 -DHX_USE_NAMESPACE=hx -DHX_USE_CONSOLE=2 \
	-std=c++23 -nostdinc++ -fno-exceptions -fno-rtti"
HX_LINK_FLAGS_="-nodefaultlibs -lc -lpthread -lm"

# Set by parse_arguments. "--verbose" or empty.
HX_VERBOSE_=""

# Set by select_native_files. The Meson native files for clang and gcc.
HX_CLANG_NATIVE_=""
HX_GCC_NATIVE_=""

parse_arguments() {
	if [ "${1:-}" = "--verbose" ]; then
		HX_VERBOSE_="--verbose"
	elif [ -n "${1:-}" ]; then
		echo "usage_error: $0 [--verbose]"
		exit 1
	fi
}

# Runs a command. Without --verbose its output is only shown when it fails.
run_quietly() {
	if [ -n "$HX_VERBOSE_" ]; then
		"$@"
	elif ! "$@" > build/command_out.txt 2>&1; then
		cat build/command_out.txt
		echo "error: $1 failed"
		exit 1
	fi
}

# -- Meson ---------------------------------------------------------------------

# Adds the Homebrew directories to PATH on macOS. Run install_brew.sh.
add_homebrew_path() {
	PATH="/opt/homebrew/bin:/opt/homebrew/sbin${PATH+:$PATH}"
	if ! command -v brew > /dev/null 2>&1; then
		echo "error: Install brew and then run install_brew.sh."
		exit 1
	fi
}

select_native_files() {
	HX_CLANG_NATIVE_=meson/clang.ini
	HX_GCC_NATIVE_=meson/gcc.ini
	if [ "$(uname -s)" = Darwin ]; then
		HX_CLANG_NATIVE_=meson/macos-clang.ini
		HX_GCC_NATIVE_=meson/macos-gcc.ini
	elif [ -x /opt/rh/gcc-toolset-15/root/usr/bin/g++ ]; then
		HX_GCC_NATIVE_=meson/gcc-toolset-15.ini
	fi
}

# The arguments are passed to "meson setup".
build_and_test_with_meson() {
	# Build artifacts are not retained.
	rm -rf "$(readlink -f build)" build; mkdir build

	# Meson requires a subproject to be inside the project using it.
	mkdir -p build/project/subprojects
	ln -s "$PWD/target/meson.build" "$PWD/target/test_target.cpp" build/project
	ln -s "$PWD" build/project/subprojects/libhatchet

	run_quietly meson setup build/meson build/project --buildtype=debug -Dc_args="$HX_C_FLAGS_" \
		-Dcpp_args="$HX_CPP_FLAGS_" -Dc_link_args="$HX_LINK_FLAGS_" -Dcpp_link_args="$HX_LINK_FLAGS_" "$@"
	run_quietly ninja -v -C build/meson -j "$HX_JOBS_"

	# The link lets the .vscode configuration debug it as build/hxtest.
	ln -s meson/hxtest_target build/hxtest

	if ! (cd build && ./hxtest > console_output.txt) \
			|| ! python3 -I tap_protocol/hxtap_consumer.py < build/console_output.txt > /dev/null; then
		cat build/console_output.txt
		echo "error: hxtest_target failed"
		exit 1
	fi
}

# Builds and tests with clang and gcc, with and without the named module.
test_meson() {
	echo "$HX_CLANG_NATIVE_ meson+ninja with textual includes..."
	build_and_test_with_meson --native-file="$HX_CLANG_NATIVE_" -Dlibhatchet:build_module=disabled

	echo "$HX_CLANG_NATIVE_ meson+ninja with named module..."
	build_and_test_with_meson --native-file="$HX_CLANG_NATIVE_"

	echo "$HX_GCC_NATIVE_ meson+ninja with textual includes..."
	build_and_test_with_meson --native-file="$HX_GCC_NATIVE_" -Dlibhatchet:build_module=disabled

	# Textual includes are built with GCC 14, e.g. Debian 13.
	echo "$HX_GCC_NATIVE_ meson+ninja with named module..."
	build_and_test_with_meson --native-file="$HX_GCC_NATIVE_"
}

# -- ESP -----------------------------------------------------------------------

test_esp() {
	HX_STATUS_=0
	env -u POSIXLY_CORRECT target/test_esp.sh --gold $HX_VERBOSE_ || HX_STATUS_=$?
	if [ "$HX_STATUS_" = 77 ]; then
		echo "target/test_esp.sh skipped."
	elif [ "$HX_STATUS_" != 0 ]; then
		exit 1
	fi
}

# -- Main ----------------------------------------------------------------------

main() {
	parse_arguments "$@"

	[ "$(uname -s)" = Darwin ] && add_homebrew_path
	select_native_files

	[ -n "$HX_VERBOSE_" ] && set -o xtrace

	test_meson
	test_esp

	echo 🪓🪓🪓
}

main "$@"
