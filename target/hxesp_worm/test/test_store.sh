#!/bin/sh
# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# Builds the host tests of hxesp_worm's store with gcc and clang and runs them in
# a new directory, with a directory standing in for the TF card. Then checks the
# card the tests left with hxesp_worm_verify.py.
#
# usage: test_store.sh [<work directory>]

set -eu

HX_TEST_DIR_="$(cd "$(dirname "$0")" && pwd)"
HX_WORM_DIR_="$(dirname "$HX_TEST_DIR_")"
HX_ROOT_DIR_="$(cd "$HX_WORM_DIR_/../.." && pwd)"
HX_WORK_DIR_="${1:-$(mktemp -d "${TMPDIR:-/tmp}/hxesp_worm_store.XXXXXX")}"

mkdir -p "$HX_WORK_DIR_"
cd "$HX_WORK_DIR_"

HX_FLAGS_="-std=c++20 -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers \
	-fno-exceptions -fno-rtti -nostdinc++ -DHX_USE_STD_LIB=0 \
	-DHX_HARDENING_MODE=HX_HARDENING_MODE_DEBUG -DHX_USE_FILE_IO=2 -DHX_USE_CONSOLE=0 \
	-DHX_USE_PROFILER=0 -DHX_USE_SLAB_ALLOCATOR=0 -DHX_USE_THREADS=0 -DHX_MAX_LINE=256 \
	-DHXESP_SDK_CARD_ROOT=\"card\" \
	-I$HX_ROOT_DIR_/include -I$HX_WORM_DIR_ -I$HX_ROOT_DIR_/target/hxesp_sdk/main"

for HX_COMPILER_ in g++ clang++; do
	if ! command -v "$HX_COMPILER_" > /dev/null 2>&1; then
		echo "skipped: $HX_COMPILER_"
		continue
	fi
	# Sanitizers where the compiler has their runtimes.
	HX_SANITIZE_="-fsanitize=address,undefined"
	if ! echo 'int main(void) { return 0; }' | "$HX_COMPILER_" $HX_SANITIZE_ -x c++ - \
			-o sanitize_probe > /dev/null 2>&1; then
		echo "no sanitizers: $HX_COMPILER_"
		HX_SANITIZE_=""
	fi
	# Word splitting of HX_FLAGS_ and HX_SANITIZE_ is intended.
	# shellcheck disable=SC2086
	"$HX_COMPILER_" $HX_FLAGS_ $HX_SANITIZE_ -o "store_test_$HX_COMPILER_" \
		"$HX_TEST_DIR_/hxesp_worm_store_test.cpp" \
		"$HX_WORM_DIR_/hxesp_worm_store.cpp" \
		"$HX_WORM_DIR_/hxesp_worm_sha256.cpp" \
		"$HX_ROOT_DIR_/target/hxesp_sdk/main/hxesp_sdk_card.cpp" \
		"$HX_ROOT_DIR_"/src/*.cpp \
		-lm
	"./store_test_$HX_COMPILER_"
	echo "passed: $HX_COMPILER_"
done

# The last test leaves two records, their files and one unrecorded file.
HX_VERIFY_="$HX_WORM_DIR_/hxesp_worm_verify.py"
python3 -I "$HX_VERIFY_" card > verify.txt
cat verify.txt
grep -q '^unrecorded: three.bin$' verify.txt
HX_CHAIN_="$(sed -n 's/^records 2 chain \([0-9a-f]\{64\}\)$/\1/p' verify.txt)"
[ -n "$HX_CHAIN_" ]
python3 -I "$HX_VERIFY_" --chain "$HX_CHAIN_" card > /dev/null

# Each of these must fail the check.
expect_failure() {
	if python3 -I "$HX_VERIFY_" "$@" > /dev/null 2>&1; then
		echo "error: hxesp_worm_verify.py passed $*" >&2
		exit 1
	fi
	echo "refused: $*"
}
expect_failure --chain "$(printf '%064d' 0)" card
rm -rf tampered
cp -R card tampered
printf 'X' | dd of=tampered/one.bin bs=1 seek=10 conv=notrunc 2> /dev/null
expect_failure tampered
rm -rf tampered
cp -R card tampered
printf 'x' >> tampered/one.bin
expect_failure tampered
rm -rf tampered
cp -R card tampered
rm tampered/+00000001
expect_failure tampered
rm -rf tampered
cp -R card tampered
rm tampered/+00000002
expect_failure --chain "$HX_CHAIN_" tampered
rm -rf tampered
echo "passed: hxesp_worm_verify.py"
