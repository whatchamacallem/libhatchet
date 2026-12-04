#!/usr/bin/env bash
# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# The test of esp_worm on an ESP32-C6-LCD-1.47. Runs the rest of its arguments,
# a command in which hxboot launches esp_worm served over USB. esp_worm joins
# the Wi-Fi network it was built with and reports its address. A run that exits
# with 77 because no board is connected ends the test with 77.
#
# The test then plays the host in a user and network namespace, where it may
# make a WireGuard interface. The namespace has only loopback, so a relay
# passes the tunnel's packets to a UDP socket to esp_worm opened outside it.
# The host and esp_worm agree on a preshared key with ML-KEM-768 in the tunnel
# and both start to use it. An encapsulation key signed by another ML-DSA-65 key
# has to get no answer. Files of several sizes are then put with TFTP, got back
# and compared. Last, a wrong preshared key has to stop handshakes.
#
# test_esp_worm.sh <key dir> <work dir> <run command>...
#
# The key directory holds the test keys. The report and the files are written
# to the work directory.
set -euo pipefail

SCRIPT_PATH=$(readlink -f "$0")

TRANSFER_SIZES=(1 511 512 513 1536 4096 70000)

# The tunnel's addresses and ports are esp_worm's defaults. The relay's port is
# the host's to choose.
HOST_TUNNEL_ADDRESS="10.9.0.1"
DEVICE_TUNNEL_ADDRESS="10.9.0.2"
TUNNEL_PORT=51820
RELAY_PORT=51821
PRESHARED_KEY_PORT=51822

# How long a wrong preshared key is given to complete a handshake. Linux
# retries a handshake after 5 seconds.
WRONG_KEY_SECONDS=3

KEY_DIRECTORY=""
WORK_DIRECTORY=""
REPORT_FILE=""
RUN_COMMAND=()

DEVICE_ADDRESS=""

RELAY_PROCESS=""

# The namespace runs this script again with only the two directories.
parse_arguments() {
	KEY_DIRECTORY="$1"
	WORK_DIRECTORY="$2"
	REPORT_FILE="$WORK_DIRECTORY/report.txt"
	shift 2
	RUN_COMMAND=("$@")
}

run_program() {
	"${RUN_COMMAND[@]}" --report "$REPORT_FILE"
}

find_device_address() {
	DEVICE_ADDRESS=$(sed -n 's/^# \([0-9.]*\) authmode .*/\1/p' "$REPORT_FILE")
	if [[ -z "$DEVICE_ADDRESS" ]]; then
		echo "error: esp_worm did not report its address." >&2
		exit 1
	fi
	echo "esp_worm is at $DEVICE_ADDRESS."
}

make_transfer_files() {
	local TRANSFER_SIZE
	for TRANSFER_SIZE in "${TRANSFER_SIZES[@]}"; do
		head -c "$TRANSFER_SIZE" /dev/urandom > "$WORK_DIRECTORY/source_$TRANSFER_SIZE.bin"
	done
}

# The socket stays in the container's network, which reaches the Wi-Fi network
# through Docker, WSL and Windows. esp_worm answers whatever address and port
# the host's handshake came from, which their address translation maps back
# here.
enter_namespace() {
	exec 3<>"/dev/udp/$DEVICE_ADDRESS/$TUNNEL_PORT"
	INSIDE_NAMESPACE=1 unshare --user --map-root-user --net "$SCRIPT_PATH" \
		"$KEY_DIRECTORY" "$WORK_DIRECTORY"
	echo "Every file came back the same."
}

session_down() {
	local EXIT_STATUS=$?
	if ((EXIT_STATUS != 0)); then
		echo "--- wg"
		wg show esp_worm0 2>/dev/null || true
		echo "--- ip"
		ip -s link show 2>/dev/null || true
	fi
	kill "$RELAY_PROCESS" 2>/dev/null || true
	wait "$RELAY_PROCESS" 2>/dev/null || true
}

# Runs in the namespace. The interface sends to the relay on loopback, which
# passes each datagram between it and fd 3, the socket to esp_worm. The relay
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
	ip link add esp_worm0 type wireguard
	wg set esp_worm0 listen-port "$TUNNEL_PORT" private-key "$KEY_DIRECTORY/host.key"
	session_peer_add /dev/null
	ip address add "$HOST_TUNNEL_ADDRESS/24" dev esp_worm0
	ip link set esp_worm0 up
}

# Runs in the namespace. Replaces esp_worm's peer with one using the preshared
# key in file $1, which ends its session. /dev/null is no key.
session_peer_add() {
	local DEVICE_KEY
	DEVICE_KEY=$(< "$KEY_DIRECTORY/device.pub")
	wg set esp_worm0 peer "$DEVICE_KEY" remove
	wg set esp_worm0 peer "$DEVICE_KEY" preshared-key "$1" \
		allowed-ips "$DEVICE_TUNNEL_ADDRESS/32" \
		endpoint "127.0.0.1:$RELAY_PORT"
}

# Runs in the namespace. Sends the encapsulation key of a new ML-KEM-768 key
# pair and its ML-DSA-65 signature, decapsulates esp_worm's ciphertext and sends
# the SHA3-256 of "esp_worm" and the secret, which esp_worm echoes before it
# uses the secret. A lost ciphertext is asked for again. A lost echo means
# esp_worm already uses the secret and no longer takes the old session's
# packets. Between the ciphertext and the confirm the key goes again with the
# signature of a new ML-DSA-65 key, which has to get no ciphertext.
session_preshared_key() {
	local KEM_KEY_FILE="$WORK_DIRECTORY/kem_key.pem"
	local ENCAPSULATION_KEY_FILE="$WORK_DIRECTORY/encapsulation_key.bin"
	local SIGNATURE_FILE="$WORK_DIRECTORY/signature.bin"
	local FORGED_KEY_FILE="$WORK_DIRECTORY/forged_signing.pem"
	local FORGED_SIGNATURE_FILE="$WORK_DIRECTORY/forged_signature.bin"
	local PRESHARED_KEY_FILE="$WORK_DIRECTORY/preshared.key"
	umask 077
	openssl genpkey -algorithm ML-KEM-768 -out "$KEM_KEY_FILE"
	# The raw key ends the SubjectPublicKeyInfo.
	openssl pkey -in "$KEM_KEY_FILE" -pubout -outform DER | tail -c 1184 \
		> "$ENCAPSULATION_KEY_FILE"
	openssl pkeyutl -sign -inkey "$KEY_DIRECTORY/host_signing.pem" \
		-in "$ENCAPSULATION_KEY_FILE" -out "$SIGNATURE_FILE" -pkeyopt context-string:esp_worm
	openssl genpkey -algorithm ML-DSA-65 -out "$FORGED_KEY_FILE"
	openssl pkeyutl -sign -inkey "$FORGED_KEY_FILE" \
		-in "$ENCAPSULATION_KEY_FILE" -out "$FORGED_SIGNATURE_FILE" -pkeyopt context-string:esp_worm
	python3 -I -c '
import base64, hashlib, pathlib, socket, subprocess, sys

device_address = (sys.argv[1], int(sys.argv[2]))
kem_key_file, encapsulation_key_file, signature_file, forged_signature_file, \
	preshared_key_file = sys.argv[3:8]
encapsulation_key = pathlib.Path(encapsulation_key_file).read_bytes()
exchange_socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
exchange_socket.settimeout(2.0)

# The signature goes in three parts that each fit the tunnel MTU.
def signed_key_datagrams(signature_path: str) -> list[bytes]:
	signature_bytes = pathlib.Path(signature_path).read_bytes()
	part_size = len(signature_bytes) // 3
	return [encapsulation_key] + [signature_bytes[part_start:part_start + part_size]
		for part_start in range(0, len(signature_bytes), part_size)]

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

ciphertext_bytes = exchange(signed_key_datagrams(signature_file), 1088, 5)
if not ciphertext_bytes:
	sys.exit("error: esp_worm sent no ciphertext.")
if exchange(signed_key_datagrams(forged_signature_file), 1088, 1):
	sys.exit("error: esp_worm took a key signed by another key.")
print("esp_worm did not take a key signed by another key.")
shared_secret = subprocess.run(["openssl", "pkeyutl", "-decap", "-inkey", kem_key_file],
	input=ciphertext_bytes, capture_output=True, check=True).stdout
confirm_digest = hashlib.sha3_256(b"esp_worm" + shared_secret).digest()
echo_bytes = exchange([confirm_digest], len(confirm_digest), 3)
if echo_bytes and echo_bytes != confirm_digest:
	sys.exit("error: esp_worm echoed a different confirm.")
print("esp_worm " + ("echoed" if echo_bytes else "did not echo") + " the confirm.")
with open(preshared_key_file, "w") as preshared_key_stream:
	preshared_key_stream.write(base64.b64encode(shared_secret).decode() + "\n")
' "$DEVICE_TUNNEL_ADDRESS" "$PRESHARED_KEY_PORT" "$KEM_KEY_FILE" "$ENCAPSULATION_KEY_FILE" \
		"$SIGNATURE_FILE" "$FORGED_SIGNATURE_FILE" "$PRESHARED_KEY_FILE"
	session_peer_add "$PRESHARED_KEY_FILE"
	echo "The tunnel uses the preshared key from ML-KEM-768."
}

# Runs in the namespace. A name is written once and lwIP takes 20 characters,
# so each file goes to a new short name. tftp-hpa can exit with 0 after a
# failed transfer, so cmp decides.
session_transfer() {
	local NAME_STEM="$EPOCHSECONDS"
	local FILE_INDEX=0
	local TRANSFER_SIZE
	for TRANSFER_SIZE in "${TRANSFER_SIZES[@]}"; do
		local SOURCE_FILE="$WORK_DIRECTORY/source_$TRANSFER_SIZE.bin"
		local REMOTE_NAME="${NAME_STEM}_$FILE_INDEX.bin"
		local RETURNED_FILE="$WORK_DIRECTORY/returned_$FILE_INDEX.bin"
		FILE_INDEX=$((FILE_INDEX + 1))
		echo "Putting $SOURCE_FILE ($TRANSFER_SIZE bytes) as $REMOTE_NAME..."
		if ! tftp -m binary "$DEVICE_TUNNEL_ADDRESS" -c put "$SOURCE_FILE" "$REMOTE_NAME"; then
			echo "error: The put of $REMOTE_NAME failed." >&2
			exit 1
		fi
		rm -f "$RETURNED_FILE"
		if ! tftp -m binary "$DEVICE_TUNNEL_ADDRESS" -c get "$REMOTE_NAME" "$RETURNED_FILE"; then
			echo "error: The get of $REMOTE_NAME failed." >&2
			exit 1
		fi
		if ! cmp "$SOURCE_FILE" "$RETURNED_FILE"; then
			echo "error: $REMOTE_NAME did not come back the same." >&2
			exit 1
		fi
		echo "$REMOTE_NAME came back the same."
	done
	wg show esp_worm0
}

# Runs in the namespace. Any packet into the tunnel starts a handshake.
session_wrong_key() {
	local WRONG_KEY_FILE="$WORK_DIRECTORY/wrong.key"
	wg genpsk > "$WRONG_KEY_FILE"
	session_peer_add "$WRONG_KEY_FILE"
	echo > "/dev/udp/$DEVICE_TUNNEL_ADDRESS/$PRESHARED_KEY_PORT"
	sleep "$WRONG_KEY_SECONDS"
	local LATEST_HANDSHAKE
	LATEST_HANDSHAKE=$(wg show esp_worm0 latest-handshakes)
	if [[ "${LATEST_HANDSHAKE##*[[:space:]]}" != 0 ]]; then
		echo "error: A wrong preshared key completed a handshake." >&2
		exit 1
	fi
	echo "A wrong preshared key completed no handshake."
}

main() {
	parse_arguments "$@"
	if [[ -n "${INSIDE_NAMESPACE:-}" ]]; then
		trap session_down EXIT
		session_up
		session_preshared_key
		session_transfer
		session_wrong_key
		return
	fi
	run_program
	find_device_address
	make_transfer_files
	enter_namespace
}

main "$@"
