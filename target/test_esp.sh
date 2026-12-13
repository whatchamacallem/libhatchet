#!/usr/bin/env bash
# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# Builds target/hxesp_sdk with ESP-IDF and tests hxesp_worm on an
# ESP32-C6-LCD-1.3. Run it again after each change to hxesp_worm. hxesp_boot
# loads hxesp_worm into RAM over USB, so flash is only written when hxesp_sdk or
# hxesp_boot differ from what the board holds.
#
# --gold then writes hxesp_worm to the gold slot and tests it again with
# hxesp_boot launching it from there.
#
# hxesp_worm joins the Wi-Fi network in ~/wifi.sh, which install_deb.sh
# describes, and reports its address.
#
# usage: target/test_esp.sh [--verbose] [--gold]

trap 'trap "" INT PIPE TERM; pkill -P $$; wait; exit 1' INT PIPE TERM
set -euo pipefail

cd "$(dirname "$(readlink -f "$0")")/.."

# A different IDF_PATH in the environment is not used.
ESP_IDF="$HOME/esp-idf"

# The desktop builds replace build with a symlink to a temporary directory.
# CMake is given the resolved path, which a reproducible build keeps out of
# hxesp_sdk.elf. Otherwise each new directory would flash the board again.
[[ -d build ]] || rm -f build
mkdir -p build/esp32c6
BUILD_DIRECTORY=$(readlink -f build/esp32c6)
WORK_DIRECTORY="$BUILD_DIRECTORY/hxesp_worm"

# The test keys, which target/hxesp_worm/hxesp_sdk.cmake makes.
KEY_DIRECTORY="$PWD/cache/keys"

WIFI_FILE="$HOME/wifi.sh"

# The vendor ID of the chip's USB Serial/JTAG.
USB_VENDOR=303a

TRANSFER_SIZES=(1 511 512 513 1536 4096 70000)

# The tunnel's addresses and ports are hxesp_worm's defaults. The relay's port
# is the host's to choose.
HOST_TUNNEL_ADDRESS="10.9.0.1"
DEVICE_TUNNEL_ADDRESS="10.9.0.2"
TUNNEL_PORT=51820
RELAY_PORT=51821
PRESHARED_KEY_PORT=51822

# How long a refused preshared key is given to complete a handshake. Linux
# retries a handshake after 5 seconds.
REFUSAL_SECONDS=3

# The start of the Python of an exchange with hxesp_worm at argv[1] and port
# argv[2]. Puts the encapsulation key in file argv[3] before the ML-DSA-65
# signature in file argv[4], in three parts that each fit the tunnel MTU.
SIGNED_KEY_PYTHON='
import pathlib, socket, sys

device_address = (sys.argv[1], int(sys.argv[2]))
signature_bytes = pathlib.Path(sys.argv[4]).read_bytes()
part_size = len(signature_bytes) // 3
signed_key_datagrams = [pathlib.Path(sys.argv[3]).read_bytes()] + [
	signature_bytes[part_start:part_start + part_size]
	for part_start in range(0, len(signature_bytes), part_size)]
exchange_socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
exchange_socket.settimeout(2.0)
'

# Set by parse_arguments.
VERBOSE=0
GOLD=0

PORT=""
USBIP_PORT=""
USBIP_ERROR=""
DEVICE_ADDRESS=""

SERVER_PROCESS=""
SERVER_OUTPUT_PROCESS=""
RELAY_PROCESS=""

parse_arguments() {
	while [[ $# -gt 0 ]]; do
		case "$1" in
			--verbose) VERBOSE=1 ;;
			--gold) GOLD=1 ;;
			*)
				echo "usage_error: $0 [--verbose] [--gold]"
				exit 1
				;;
		esac
		shift
	done
}

skip_test() {
	echo "warning: $1 Not tested."
	exit 77
}

# Runs a command. Without --verbose its output is only shown when it fails.
run_quietly() {
	if ((VERBOSE == 1)); then
		"$@"
	elif ! "$@" > "$BUILD_DIRECTORY/command_out.txt" 2>&1; then
		cat "$BUILD_DIRECTORY/command_out.txt"
		echo "error: $1 failed"
		exit 1
	fi
}

# -- Build ---------------------------------------------------------------------

# export.sh does not support set -u.
load_environment() {
	set +u
	. "$ESP_IDF/export.sh" || return 1
	set -u
}

# Ninja configures again when the CMake files change.
build_images() {
	if [[ ! -f "$ESP_IDF/export.sh" ]]; then
		skip_test "ESP-IDF requires $ESP_IDF."
	fi
	echo "Building $BUILD_DIRECTORY..."
	run_quietly load_environment
	if [[ ! -f "$BUILD_DIRECTORY/build.ninja" ]]; then
		run_quietly cmake -S target/hxesp_sdk -B "$BUILD_DIRECTORY" -G Ninja
	fi
	run_quietly cmake --build "$BUILD_DIRECTORY" -j \
		"${HX_MAX_JOBS:-$(getconf _NPROCESSORS_ONLN)}"
}

# -- Board ---------------------------------------------------------------------

# udev adds the link after it sets the permissions of the port.
find_port() {
	local PORT_LINKS=(/dev/serial/by-id/usb-Espressif_*)
	[[ -e "${PORT_LINKS[0]}" ]] && PORT=$(readlink -f "${PORT_LINKS[0]}")
}

# In a container, the board is shared by usbipd-win on the host "windows". When
# Windows loses the board during an attach, hxesp_sdk reconnects it in about 15
# seconds. The board is detached on exit because it is attached through this
# container's network. Once the container is gone, opening the port hangs.
attach_board() {
	local BUS_IDENTIFIER LISTING
	if ! LISTING=$(usbip list -r windows 2>&1); then
		USBIP_ERROR=${LISTING##*$'\n'}
		return 1
	fi
	BUS_IDENTIFIER=$(sed -n "s/^[[:space:]]*\([0-9][0-9.-]*\): .*($USB_VENDOR:[0-9a-f]*)\$/\1/p" <<<"$LISTING" |
		head -n 1)
	[[ -n "$BUS_IDENTIFIER" ]] || return 1
	local ATTEMPT
	for ATTEMPT in {1..6}; do
		if usbip attach -r windows -b "$BUS_IDENTIFIER"; then
			USBIP_PORT=$(grep -l " $BUS_IDENTIFIER\$" /var/run/vhci_hcd/port* | sed "s/.*port//")
			trap 'usbip detach -p "$USBIP_PORT" > /dev/null 2>&1' EXIT
			break
		fi
		sleep 5
	done
	for ATTEMPT in {1..50}; do
		find_port && return
		sleep 0.1
	done
	return 1
}

check_board() {
	if [[ ! -f "$WIFI_FILE" ]]; then
		skip_test "$WIFI_FILE is missing, so hxesp_worm has no Wi-Fi."
	fi
	find_port || attach_board || skip_test "No ESP32-C6 is connected${USBIP_ERROR:+ ($USBIP_ERROR)}."
}

# Writes the files of the flash arguments in file $1 that the board does not
# already hold.
flash_changes() (
	cd "$BUILD_DIRECTORY" && python -m esptool --chip esp32c6 --port "$PORT" \
		--after no-reset write-flash --no-progress --skip-flashed "@$1"
)

# -- Server --------------------------------------------------------------------

make_transfer_files() {
	local TRANSFER_SIZE
	for TRANSFER_SIZE in "${TRANSFER_SIZES[@]}"; do
		head -c "$TRANSFER_SIZE" /dev/urandom > "$WORK_DIRECTORY/source_$TRANSFER_SIZE.bin"
	done
}

# Resets the board and serves hxesp_worm to hxesp_boot. Passes on the output,
# in which hxesp_worm reports its address before its TAP document waits for the
# host. The arguments are the server's.
server_start() {
	local ROOT_DIRECTORY="$BUILD_DIRECTORY/hxesp_boot_root"
	mkdir -p "$ROOT_DIRECTORY"
	cp "$BUILD_DIRECTORY/hxesp_worm.hxb" "$ROOT_DIRECTORY/hxesp_boot.hxb"
	exec 5< <(PYTHONPATH="tap_protocol:target/hxesp_boot/server" exec python \
		target/hxesp_boot/server_usb/hxesp_boot_server.py --port "$PORT" \
		--root "$ROOT_DIRECTORY" "$@")
	SERVER_PROCESS=$!
	DEVICE_ADDRESS=""
	local SERVER_LINE
	while IFS= read -r SERVER_LINE <&5; do
		echo "$SERVER_LINE"
		if [[ "$SERVER_LINE" =~ ^#\ ([0-9.]+)\ authmode\  ]]; then
			DEVICE_ADDRESS=${BASH_REMATCH[1]}
			break
		fi
	done
	cat <&5 &
	SERVER_OUTPUT_PROCESS=$!
}

# Returns the status of the server, which fails when the TAP document does.
server_finish() {
	local SERVER_STATUS=0
	wait "$SERVER_PROCESS" || SERVER_STATUS=$?
	wait "$SERVER_OUTPUT_PROCESS"
	return "$SERVER_STATUS"
}

# -- Session -------------------------------------------------------------------

# The socket stays in the container's network, which reaches the Wi-Fi network
# through Docker, WSL and Windows. hxesp_worm answers whatever address and port
# the host's handshake came from, which their address translation maps back
# here.
enter_namespace() {
	exec 3<>"/dev/udp/$DEVICE_ADDRESS/$TUNNEL_PORT"
	INSIDE_NAMESPACE=1 unshare --user --map-root-user --net target/test_esp.sh
}

session_down() {
	local EXIT_STATUS=$?
	if ((EXIT_STATUS != 0)); then
		echo "--- wg"
		wg show hxesp_worm0 2>/dev/null || true
		echo "--- ip"
		ip -s link show 2>/dev/null || true
	fi
	kill "$RELAY_PROCESS" 2>/dev/null || true
	wait "$RELAY_PROCESS" 2>/dev/null || true
}

# Runs in the namespace. The interface sends to the relay on loopback, which
# passes each datagram between it and fd 3, the socket to hxesp_worm. The relay
# reports once it is bound.
session_up() {
	ip link set lo up
	exec 4< <(python3 -I -c '
import select, socket, sys

device_socket = socket.socket(fileno=3)
tunnel_socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
tunnel_socket.bind(("127.0.0.1", int(sys.argv[1])))
tunnel_socket.connect(("127.0.0.1", int(sys.argv[2])))
print("bound", flush=True)
socket_pairs = {device_socket: tunnel_socket, tunnel_socket: device_socket}
while True:
	ready_sockets, _, _ = select.select(list(socket_pairs), [], [])
	for ready_socket in ready_sockets:
		socket_pairs[ready_socket].send(ready_socket.recv(65535))
' "$RELAY_PORT" "$TUNNEL_PORT")
	RELAY_PROCESS=$!
	if ! read -r -u 4; then
		echo "error: The relay did not start." >&2
		exit 1
	fi
	ip link add hxesp_worm0 type wireguard
	wg set hxesp_worm0 listen-port "$TUNNEL_PORT" private-key "$KEY_DIRECTORY/host.key"
	ip address add "$HOST_TUNNEL_ADDRESS/24" dev hxesp_worm0
	ip link set hxesp_worm0 up
}

# Runs in the namespace. Replaces hxesp_worm's peer with one using the preshared
# key in file $1, which ends its session. /dev/null is no key.
session_peer_add() {
	local DEVICE_KEY
	DEVICE_KEY=$(< "$KEY_DIRECTORY/device.pub")
	wg set hxesp_worm0 peer "$DEVICE_KEY" remove
	wg set hxesp_worm0 peer "$DEVICE_KEY" preshared-key "$1" \
		allowed-ips "$DEVICE_TUNNEL_ADDRESS/32" \
		endpoint "127.0.0.1:$RELAY_PORT"
}

# Runs in the namespace. Uses the preshared key in file $1, /dev/null for none,
# and has a packet into the tunnel start a handshake, which has to fail.
session_refused() {
	session_peer_add "$1"
	echo > "/dev/udp/$DEVICE_TUNNEL_ADDRESS/$PRESHARED_KEY_PORT"
	sleep "$REFUSAL_SECONDS"
	local LATEST_HANDSHAKE
	LATEST_HANDSHAKE=$(wg show hxesp_worm0 latest-handshakes)
	if [[ "${LATEST_HANDSHAKE##*[[:space:]]}" != 0 ]]; then
		echo "error: $2 completed a handshake." >&2
		exit 1
	fi
	echo "$2 completed no handshake."
}

# Runs in the namespace. Sends the encapsulation key of a new ML-KEM-768 key
# pair and its ML-DSA-65 signature, decapsulates hxesp_worm's ciphertext and
# sends the SHA3-256 of "hxesp_worm" and the secret, which hxesp_worm echoes
# before it uses the secret. A lost ciphertext is asked for again. A lost echo
# means hxesp_worm already uses the secret and no longer takes the old session's
# packets. Then the key goes again with the signature of a new ML-DSA-65 key,
# which has to get no ciphertext.
session_preshared_key() {
	local KEM_KEY_FILE="$WORK_DIRECTORY/kem_key.pem"
	local ENCAPSULATION_KEY_FILE="$WORK_DIRECTORY/encapsulation_key.bin"
	local SIGNATURE_FILE="$WORK_DIRECTORY/signature.bin"
	local FORGED_KEY_FILE="$WORK_DIRECTORY/forged_signing.pem"
	local FORGED_SIGNATURE_FILE="$WORK_DIRECTORY/forged_signature.bin"
	local PRESHARED_KEY_FILE="$WORK_DIRECTORY/exchanged.key"
	umask 077
	openssl genpkey -algorithm ML-KEM-768 -out "$KEM_KEY_FILE"
	# The raw key ends the SubjectPublicKeyInfo.
	openssl pkey -in "$KEM_KEY_FILE" -pubout -outform DER | tail -c 1184 \
		> "$ENCAPSULATION_KEY_FILE"
	openssl pkeyutl -sign -inkey "$KEY_DIRECTORY/host_signing.pem" \
		-in "$ENCAPSULATION_KEY_FILE" -out "$SIGNATURE_FILE" -pkeyopt context-string:hxesp_worm
	openssl genpkey -algorithm ML-DSA-65 -out "$FORGED_KEY_FILE"
	openssl pkeyutl -sign -inkey "$FORGED_KEY_FILE" \
		-in "$ENCAPSULATION_KEY_FILE" -out "$FORGED_SIGNATURE_FILE" \
		-pkeyopt context-string:hxesp_worm
	python3 -I -c "$SIGNED_KEY_PYTHON"'
import base64, hashlib, subprocess

def exchange(request_datagrams: list[bytes], reply_size: int, attempt_count: int) -> bytes:
	for _ in range(attempt_count):
		for request_bytes in request_datagrams:
			exchange_socket.sendto(request_bytes, device_address)
		try:
			reply_bytes = exchange_socket.recv(65535)
		except TimeoutError:
			continue
		if len(reply_bytes) == reply_size:
			return reply_bytes
	return b""

kem_key_file, preshared_key_file = sys.argv[5:7]
ciphertext_bytes = exchange(signed_key_datagrams, 1088, 10)
if not ciphertext_bytes:
	sys.exit("error: hxesp_worm sent no ciphertext.")
shared_secret = subprocess.run(["openssl", "pkeyutl", "-decap", "-inkey", kem_key_file],
	input=ciphertext_bytes, capture_output=True, check=True).stdout
confirm_digest = hashlib.sha3_256(b"hxesp_worm" + shared_secret).digest()
echo_bytes = exchange([confirm_digest], len(confirm_digest), 3)
if echo_bytes and echo_bytes != confirm_digest:
	sys.exit("error: hxesp_worm echoed a different confirm.")
print("hxesp_worm " + ("echoed" if echo_bytes else "did not echo") + " the confirm.")
with open(preshared_key_file, "w") as preshared_key_stream:
	preshared_key_stream.write(base64.b64encode(shared_secret).decode() + "\n")
' "$DEVICE_TUNNEL_ADDRESS" "$PRESHARED_KEY_PORT" "$ENCAPSULATION_KEY_FILE" "$SIGNATURE_FILE" \
		"$KEM_KEY_FILE" "$PRESHARED_KEY_FILE"
	session_peer_add "$PRESHARED_KEY_FILE"
	echo "The tunnel uses the preshared key from ML-KEM-768."
	python3 -I -c "$SIGNED_KEY_PYTHON"'
for request_bytes in signed_key_datagrams:
	exchange_socket.sendto(request_bytes, device_address)
try:
	exchange_socket.recv(65535)
	sys.exit("error: hxesp_worm answered a key signed by another key.")
except TimeoutError:
	print("hxesp_worm did not answer a key signed by another key.")
' "$DEVICE_TUNNEL_ADDRESS" "$PRESHARED_KEY_PORT" "$ENCAPSULATION_KEY_FILE" \
		"$FORGED_SIGNATURE_FILE"
}

# Runs in the namespace. Each upload is a manifest and then its archive, named
# by a time no file has, so each run uses times from now on. hxesp_worm reads
# neither file, so random bytes of each size stand in for an archive, with a
# JSON manifest listing one file. tftp-hpa can exit with 0 after a failed
# transfer, so cmp decides.
session_transfer() {
	# session_worm uses it too.
	UPLOAD_TIME="$EPOCHSECONDS"
	local FILE_INDEX=0
	local TRANSFER_SIZE
	for TRANSFER_SIZE in "${TRANSFER_SIZES[@]}"; do
		local SOURCE_FILE="$WORK_DIRECTORY/source_$TRANSFER_SIZE.bin"
		local NAME_STEM
		NAME_STEM=$(printf '%08X' $((UPLOAD_TIME + FILE_INDEX)))
		FILE_INDEX=$((FILE_INDEX + 1))
		local MANIFEST_FILE="$WORK_DIRECTORY/$NAME_STEM.TXT"
		local SOURCE_HASH
		SOURCE_HASH=$(sha256sum "$SOURCE_FILE" | cut -c 1-64)
		{
			printf '{\n "format": "hxesp_worm manifest 1",\n'
			printf ' "archive": {"size": %s, "sha256": "%s"},\n' "$TRANSFER_SIZE" "$SOURCE_HASH"
			printf ' "entries": [\n  {"path": "source_%s.bin", "type": "file", "size": %s,' \
				"$TRANSFER_SIZE" "$TRANSFER_SIZE"
			printf ' "mode": "0644", "mtime": 0}\n ]\n}\n'
		} > "$MANIFEST_FILE"
		local LOCAL_FILE REMOTE_NAME
		for LOCAL_FILE in "$MANIFEST_FILE" "$SOURCE_FILE"; do
			REMOTE_NAME="$NAME_STEM.TXZ"
			[[ "$LOCAL_FILE" == "$MANIFEST_FILE" ]] && REMOTE_NAME="$NAME_STEM.TXT"
			local RETURNED_FILE="$WORK_DIRECTORY/returned_$REMOTE_NAME"
			echo "Putting $LOCAL_FILE ($(stat -c %s "$LOCAL_FILE") bytes) as $REMOTE_NAME..."
			if ! tftp -m binary "$DEVICE_TUNNEL_ADDRESS" -c put "$LOCAL_FILE" "$REMOTE_NAME"; then
				echo "error: The put of $REMOTE_NAME failed." >&2
				exit 1
			fi
			rm -f "$RETURNED_FILE"
			if ! tftp -m binary "$DEVICE_TUNNEL_ADDRESS" -c get "$REMOTE_NAME" "$RETURNED_FILE"; then
				echo "error: The get of $REMOTE_NAME failed." >&2
				exit 1
			fi
			if ! cmp "$LOCAL_FILE" "$RETURNED_FILE"; then
				echo "error: $REMOTE_NAME did not come back the same." >&2
				exit 1
			fi
			echo "$REMOTE_NAME came back the same."
		done
	done
	wg show hxesp_worm0
}

# Runs in the namespace. A put over an upload or a commit record changes
# nothing, an archive with no manifest before it is refused, and datagrams too
# short for a TFTP header are dropped without harm. Then
# hxesp_worm_verify.py reads every record and file back and checks them, and
# that the chain of the last run is still one of the records' chains. Delete
# build/esp32c6/hxesp_worm_chain.txt after changing cards.
session_worm() {
	local FIRST_NAME
	FIRST_NAME="$(printf '%08X' "$UPLOAD_TIME").TXZ"
	local OTHER_FILE="$WORK_DIRECTORY/source_${TRANSFER_SIZES[1]}.bin"
	local RETURNED_FILE="$WORK_DIRECTORY/returned_again.bin"
	local TARGET_NAME
	for TARGET_NAME in "$FIRST_NAME" +00000001; do
		local BEFORE_FILE="$WORK_DIRECTORY/before.bin"
		rm -f "$BEFORE_FILE" "$RETURNED_FILE"
		tftp -m binary "$DEVICE_TUNNEL_ADDRESS" -c get "$TARGET_NAME" "$BEFORE_FILE" || true
		tftp -m binary "$DEVICE_TUNNEL_ADDRESS" -c put "$OTHER_FILE" "$TARGET_NAME" || true
		tftp -m binary "$DEVICE_TUNNEL_ADDRESS" -c get "$TARGET_NAME" "$RETURNED_FILE" || true
		if [[ ! -s "$BEFORE_FILE" ]] || ! cmp "$BEFORE_FILE" "$RETURNED_FILE"; then
			echo "error: A put over $TARGET_NAME changed it or it could not be read." >&2
			exit 1
		fi
		echo "A put over $TARGET_NAME changed nothing."
	done
	local LONE_NAME
	LONE_NAME="$(printf '%08X' $((UPLOAD_TIME + 100))).TXZ"
	rm -f "$RETURNED_FILE"
	tftp -m binary "$DEVICE_TUNNEL_ADDRESS" -c put "$OTHER_FILE" "$LONE_NAME" || true
	tftp -m binary "$DEVICE_TUNNEL_ADDRESS" -c get "$LONE_NAME" "$RETURNED_FILE" || true
	if [[ -s "$RETURNED_FILE" ]]; then
		echo "error: hxesp_worm took $LONE_NAME with no manifest before it." >&2
		exit 1
	fi
	echo "hxesp_worm refused $LONE_NAME with no manifest before it."
	# BEFORE_FILE has the last record read above.
	local SHORT_DATAGRAM
	for SHORT_DATAGRAM in '\x01' '\x00\x01' '\x00\x02\x41'; do
		printf '%b' "$SHORT_DATAGRAM" > "/dev/udp/$DEVICE_TUNNEL_ADDRESS/69"
	done
	rm -f "$RETURNED_FILE"
	if ! tftp -m binary "$DEVICE_TUNNEL_ADDRESS" -c get +00000001 "$RETURNED_FILE" \
			|| ! cmp "$BEFORE_FILE" "$RETURNED_FILE"; then
		echo "error: hxesp_worm did not serve after short datagrams." >&2
		exit 1
	fi
	echo "hxesp_worm served after short datagrams."

	local CHAIN_FILE="$BUILD_DIRECTORY/hxesp_worm_chain.txt"
	local CHAIN_ARGUMENTS=()
	if [[ -s "$CHAIN_FILE" ]]; then
		CHAIN_ARGUMENTS=(--chain "$(<"$CHAIN_FILE")")
	fi
	local VERIFY_OUTPUT
	VERIFY_OUTPUT=$(python3 -I target/hxesp_worm/hxesp_worm_verify.py "${CHAIN_ARGUMENTS[@]}" \
		--tftp "$DEVICE_TUNNEL_ADDRESS")
	echo "$VERIFY_OUTPUT"
	sed -n 's/^records [0-9]* chain \([0-9a-f]\{64\}\)$/\1/p' <<< "$VERIFY_OUTPUT" > "$CHAIN_FILE"
}

# Runs in the namespace. hxesp_worm starts with the key the PC host programmed
# it with.
session_main() {
	trap session_down EXIT
	session_up
	session_refused /dev/null "No preshared key"
	session_peer_add "$KEY_DIRECTORY/preshared.key"
	session_preshared_key
	session_transfer
	session_worm
	local WRONG_KEY_FILE="$WORK_DIRECTORY/wrong.key"
	wg genpsk > "$WRONG_KEY_FILE"
	session_refused "$WRONG_KEY_FILE" "A wrong preshared key"
}

# -- Main ----------------------------------------------------------------------

# The arguments are the server's.
test_worm() (
	server_start "$@"
	SESSION_PASSED=0
	if [[ -n "$DEVICE_ADDRESS" ]] && enter_namespace; then
		SESSION_PASSED=1
	fi
	if ! server_finish; then
		echo "error: A test failed, the program crashed or the report did not finish."
		exit 1
	fi
	if ((SESSION_PASSED == 0)); then
		echo "error: The host's side of the test failed."
		exit 1
	fi
)

main() {
	if [[ -n "${INSIDE_NAMESPACE:-}" ]]; then
		session_main
		return
	fi
	parse_arguments "$@"
	build_images
	check_board
	make_transfer_files

	echo "Testing hxesp_worm over USB..."
	run_quietly flash_changes flash_args
	run_quietly test_worm

	# The refused image fails test suite 1.
	if ((GOLD == 1)); then
		echo "Testing hxesp_worm in the gold slot..."
		run_quietly flash_changes gold-flash_args
		run_quietly test_worm --gold-run --expected-failures 1
	fi

	echo 🪓🪓🪓
}

main "$@"
