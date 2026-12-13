#!/bin/sh
# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# Builds the host tests of hxesp_worm's store with gcc and clang and runs them in
# a new directory, with a directory standing in for the TF card. Then checks the
# card the tests left with hxesp_worm_verify.py, and sends uploads made by
# hxesp_worm_pack.py through the store.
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

HX_LAST_COMPILER_=""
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
	HX_LAST_COMPILER_="$HX_COMPILER_"
done

[ -n "$HX_LAST_COMPILER_" ]

# The last test leaves five records, their files and one unrecorded archive.
HX_VERIFY_="$HX_WORM_DIR_/hxesp_worm_verify.py"
HX_PACK_="$HX_WORM_DIR_/hxesp_worm_pack.py"
python3 -I "$HX_VERIFY_" card > verify.txt
cat verify.txt
grep -q '^unrecorded: 202512/692CDB83.TXZ$' verify.txt
grep -q '^no archive yet: 692CDB83.TXT$' verify.txt
HX_CHAIN_="$(sed -n 's/^records 5 chain \([0-9a-f]\{64\}\)$/\1/p' verify.txt)"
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
printf 'X' | dd of=tampered/202512/692CDB81.TXZ bs=1 seek=10 conv=notrunc 2> /dev/null
expect_failure tampered
rm -rf tampered
cp -R card tampered
printf 'x' >> tampered/202512/692CDB81.TXT
expect_failure tampered
rm -rf tampered
cp -R card tampered
rm tampered/+00000/+00000001
expect_failure tampered
rm -rf tampered
cp -R card tampered
rm tampered/+00000/+00000002
expect_failure --chain "$HX_CHAIN_" tampered
rm -rf tampered
echo "passed: hxesp_worm_verify.py"

# Uploads made by hxesp_worm_pack.py go through the store and check with their
# manifests. A manifest that is false is still committed, because the store
# never reads it, and only --listings finds it.
rm -rf pack
mkdir -p pack/source/folder pack/upload
printf 'one\n' > pack/source/one.txt
printf 'two\n' > pack/source/folder/two.txt
ln -s one.txt pack/source/link
# A name in UTF-8 and a byte that is not.
printf 'x' > "$(printf 'pack/source/caf\303\251 \377.txt')"
python3 -I "$HX_PACK_" --time 1790000000 --output pack/upload pack/source > /dev/null
python3 -I "$HX_PACK_" --time 1790000001 --output pack/upload pack/source/one.txt > /dev/null
[ -f pack/upload/6AB13B80.TXT ] && [ -f pack/upload/6AB13B80.TXZ ]
[ -f pack/upload/6AB13B81.TXT ] && [ -f pack/upload/6AB13B81.TXZ ]
# The manifest is UTF-8 JSON a client can read alone.
python3 -I -c '
import hashlib, json, sys
manifest_bytes = open(sys.argv[1], "rb").read()
manifest = json.loads(manifest_bytes.decode("utf-8"))
archive_bytes = open(sys.argv[2], "rb").read()
assert manifest["format"] == "hxesp_worm manifest 1", manifest
assert manifest["archive"] == {"size": len(archive_bytes),
	"sha256": hashlib.sha256(archive_bytes).hexdigest()}, manifest
entries = {entry["path"]: entry for entry in manifest["entries"]}
assert entries["source"]["type"] == "dir", entries
two_entry = entries["source/folder/two.txt"]
assert two_entry == {"path": "source/folder/two.txt", "type": "file", "size": 4,
	"mode": two_entry["mode"], "mtime": two_entry["mtime"]}, two_entry
assert entries["source/link"]["type"] == "symlink", entries
assert entries["source/link"]["target"] == "one.txt", entries
assert "source/café \udcff.txt" in entries, entries
' pack/upload/6AB13B80.TXT pack/upload/6AB13B80.TXZ
if python3 -I "$HX_PACK_" --time 1790000001 --output pack/upload pack/source > /dev/null 2>&1; then
	echo "error: hxesp_worm_pack.py wrote over an upload" >&2
	exit 1
fi
# One false manifest lists a file its archive does not hold, and one names
# another archive.
cp pack/upload/6AB13B81.TXZ pack/upload/6AB13B82.TXZ
sed 's/one\.txt/other.txt/' pack/upload/6AB13B81.TXT > pack/upload/6AB13B82.TXT
cp pack/upload/6AB13B81.TXZ pack/upload/6AB13B83.TXZ
cp pack/upload/6AB13B80.TXT pack/upload/6AB13B83.TXT
mkdir pack/run
(cd pack/run && "../../store_test_$HX_LAST_COMPILER_" upload ../upload/6AB13B80.TXT \
	../upload/6AB13B80.TXZ ../upload/6AB13B81.TXT ../upload/6AB13B81.TXZ)
# Both files of an upload are in the folder of its month.
[ -f pack/run/card/202609/6AB13B80.TXT ] && [ -f pack/run/card/202609/6AB13B80.TXZ ]
python3 -I "$HX_VERIFY_" --listings pack/run/card
for HX_FALSE_ in 6AB13B82 6AB13B83; do
	rm -rf pack/false
	cp -R pack/run pack/false
	(cd pack/false && "../../store_test_$HX_LAST_COMPILER_" upload "../upload/$HX_FALSE_.TXT" \
		"../upload/$HX_FALSE_.TXZ")
	python3 -I "$HX_VERIFY_" pack/false/card > /dev/null
	expect_failure --listings pack/false/card
done
# An archive out of order is refused by the store.
if (cd pack/run && "../../store_test_$HX_LAST_COMPILER_" upload ../upload/6AB13B82.TXZ); then
	echo "error: the store took an archive out of order" >&2
	exit 1
fi
echo "passed: hxesp_worm_pack.py"
