#!/usr/bin/env bash
# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# The test of esp_worm on an ESP32-C6-LCD-1.47. Runs the rest of its arguments,
# a command in which hxboot launches esp_worm and that judges its TAP document.
# esp_worm joins the Wi-Fi network it was built with and reports its address. A
# run that exits with 77 because no board is connected ends the test with 77.
#
# While the document is open the test plays the host in a user and network
# namespace, where it may make a WireGuard interface. The namespace has only
# loopback, so a relay passes the tunnel's packets to a UDP socket to esp_worm
# opened outside it. A handshake without the provisioned preshared key has to
# fail. With it, the host and esp_worm agree on a new preshared key with
# ML-KEM-768 in the tunnel, which esp_worm's TAP document checks, and both
# start to use it. An encapsulation key signed by another ML-DSA-65 key then has
# to get no answer. Files of several sizes are put with TFTP, got back and
# compared. Last, a wrong preshared key has to stop handshakes.
#
# test_esp_worm.sh <key dir> <work dir> <run command>...
#
# The key directory holds the test keys. The files are written to the work
# directory.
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

# How long a refused preshared key is given to complete a handshake. Linux
# retries a handshake after 5 seconds.
REFUSAL_SECONDS=3

# The start of the Python of an exchange with esp_worm at argv[1] and port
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

KEY_DIRECTORY=""
WORK_DIRECTORY=""
RUN_COMMAND=()

DEVICE_ADDRESS=""

RUN_PROCESS=""
RUN_OUTPUT_PROCESS=""
RELAY_PROCESS=""

# The namespace runs this script again with only the two directories.
parse_arguments() {
	KEY_DIRECTORY="$1"
	WORK_DIRECTORY="$2"
	shift 2
	RUN_COMMAND=("$@")
}

# Starts the run and passes on its output, in which esp_worm reports its
# address before its TAP document waits for the host.
run_start() {
	exec 5< <("${RUN_COMMAND[@]}")
	RUN_PROCESS=$!
	local RUN_LINE
	while IFS= read -r RUN_LINE <&5; do
		echo "$RUN_LINE"
		if [[ "$RUN_LINE" =~ ^#\ ([0-9.]+)\ authmode\  ]]; then
			DEVICE_ADDRESS=${BASH_REMATCH[1]}
			break
		fi
	done
	cat <&5 &
	RUN_OUTPUT_PROCESS=$!
}

# Returns the status of the run, which fails when the TAP document does.
run_finish() {
	local RUN_STATUS=0
	wait "$RUN_PROCESS" || RUN_STATUS=$?
	wait "$RUN_OUTPUT_PROCESS"
	return "$RUN_STATUS"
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

# Runs in the namespace. Uses the preshared key in file $1, /dev/null for none,
# and has a packet into the tunnel start a handshake, which has to fail.
session_refused() {
	session_peer_add "$1"
	echo > "/dev/udp/$DEVICE_TUNNEL_ADDRESS/$PRESHARED_KEY_PORT"
	sleep "$REFUSAL_SECONDS"
	local LATEST_HANDSHAKE
	LATEST_HANDSHAKE=$(wg show esp_worm0 latest-handshakes)
	if [[ "${LATEST_HANDSHAKE##*[[:space:]]}" != 0 ]]; then
		echo "error: $2 completed a handshake." >&2
		exit 1
	fi
	echo "$2 completed no handshake."
}

# Runs in the namespace. Sends the encapsulation key of a new ML-KEM-768 key
# pair and its ML-DSA-65 signature, decapsulates esp_worm's ciphertext and sends
# the SHA3-256 of "esp_worm" and the secret, which esp_worm echoes before it
# uses the secret. A lost ciphertext is asked for again. A lost echo means
# esp_worm already uses the secret and no longer takes the old session's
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
		-in "$ENCAPSULATION_KEY_FILE" -out "$SIGNATURE_FILE" -pkeyopt context-string:esp_worm
	openssl genpkey -algorithm ML-DSA-65 -out "$FORGED_KEY_FILE"
	openssl pkeyutl -sign -inkey "$FORGED_KEY_FILE" \
		-in "$ENCAPSULATION_KEY_FILE" -out "$FORGED_SIGNATURE_FILE" -pkeyopt context-string:esp_worm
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
ciphertext_bytes = exchange(signed_key_datagrams, 1088, 5)
if not ciphertext_bytes:
	sys.exit("error: esp_worm sent no ciphertext.")
shared_secret = subprocess.run(["openssl", "pkeyutl", "-decap", "-inkey", kem_key_file],
	input=ciphertext_bytes, capture_output=True, check=True).stdout
confirm_digest = hashlib.sha3_256(b"esp_worm" + shared_secret).digest()
echo_bytes = exchange([confirm_digest], len(confirm_digest), 3)
if echo_bytes and echo_bytes != confirm_digest:
	sys.exit("error: esp_worm echoed a different confirm.")
print("esp_worm " + ("echoed" if echo_bytes else "did not echo") + " the confirm.")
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
	sys.exit("error: esp_worm answered a key signed by another key.")
except TimeoutError:
	print("esp_worm did not answer a key signed by another key.")
' "$DEVICE_TUNNEL_ADDRESS" "$PRESHARED_KEY_PORT" "$ENCAPSULATION_KEY_FILE" \
		"$FORGED_SIGNATURE_FILE"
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

main() {
	parse_arguments "$@"
	if [[ -n "${INSIDE_NAMESPACE:-}" ]]; then
		trap session_down EXIT
		session_up
		# esp_worm starts with the key the PC host programmed it with.
		session_refused /dev/null "No preshared key"
		session_peer_add "$KEY_DIRECTORY/preshared.key"
		session_preshared_key
		session_transfer
		local WRONG_KEY_FILE="$WORK_DIRECTORY/wrong.key"
		wg genpsk > "$WRONG_KEY_FILE"
		session_refused "$WRONG_KEY_FILE" "A wrong preshared key"
		return
	fi
	make_transfer_files
	run_start
	if [[ -z "$DEVICE_ADDRESS" ]]; then
		run_finish
		echo "error: esp_worm did not report its address." >&2
		exit 1
	fi
	echo "esp_worm is at $DEVICE_ADDRESS."
	local SESSION_STATUS=0
	enter_namespace || SESSION_STATUS=$?
	run_finish
	if ((SESSION_STATUS != 0)); then
		exit "$SESSION_STATUS"
	fi
	echo "Every file came back the same."
}

main "$@"
