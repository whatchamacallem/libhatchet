#!/bin/sh
# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.
#
# The wslc container entrypoint, run as root. ThreadSanitizer requires the
# session VM's ASLR entropy to be lowered, which requires --cap-add SYS_ADMIN.
# With --cap-add SYS_MODULE and usbip, the plugdev group can attach USB
# devices and load the WireGuard module.
#

set -eu

# The setting belongs to the session VM, so only its first container lowers it.
lower_address_randomization() {
	[ "$(cat /proc/sys/vm/mmap_rnd_bits)" -gt 28 ] || return 0

	export LIBMOUNT_FORCE_MOUNT2=always
	if ! (mount -o remount,bind,rw,nosuid,nodev,noexec /proc/sys &&
			echo 28 >/proc/sys/vm/mmap_rnd_bits); then
		echo "error: ThreadSanitizer requires vm.mmap_rnd_bits <= 28. Run with --cap-add SYS_ADMIN." >&2
		exit 1
	fi
	mount -o remount,bind,ro,nosuid,nodev,noexec /proc/sys
}

can_attach_devices() {
	command -v usbip >/dev/null &&
		[ $((0x$(awk '/^CapEff:/ {print $2}' /proc/self/status) >> 16 & 1)) = 1 ]
}

# usbipd-win is reached as "windows". wslc names the Windows host
# host.wslc.internal (session.hostLoopback), and the name is looked up on every
# start because a session VM's addresses do not outlive it.
name_windows_address() {
	local HX_ADDRESS_
	HX_ADDRESS_=$(getent hosts host.wslc.internal | awk '{print $1; exit}')
	[ -n "$HX_ADDRESS_" ] || return 0

	# /etc/hosts is a bind mount that lasts as long as the container, so a
	# stale line is replaced in place.
	{ grep -v '[[:space:]]windows$' /etc/hosts || true; printf '%s\twindows\n' "$HX_ADDRESS_"; } >/run/hosts.windows
	cat /run/hosts.windows >/etc/hosts
	rm -f /run/hosts.windows
}

# The Wi-Fi network for target/test_esp.sh.
write_wifi_script() {
	local HX_FILE_=/home/t/wifi.sh
	if [ -n "${HX_WIFI_SCRIPT:-}" ] && [ ! -f "$HX_FILE_" ]; then
		install -o t -g t -m 600 /dev/null "$HX_FILE_"
		echo "$HX_WIFI_SCRIPT" | base64 -d >"$HX_FILE_"
	fi
}

# wslc has no option to allow more devices, so Docker's cgroup device programs
# are detached with bpf(2).
remove_device_filter() {
	python3 - <<'EOF'
import ctypes, os, struct

BPF_PROG_DETACH, BPF_PROG_GET_FD_BY_ID, BPF_PROG_QUERY = 9, 13, 16
BPF_CGROUP_DEVICE = 6
SYS_BPF = {'x86_64': 321, 'aarch64': 280}[os.uname().machine]

libc = ctypes.CDLL(None, use_errno=True)

def call_packet_filter(command, layout, *fields):
	attr = ctypes.create_string_buffer(struct.pack(layout, *fields), 64)
	result = libc.syscall(SYS_BPF, command, attr, len(attr))
	if result < 0:
		raise OSError(ctypes.get_errno(), os.strerror(ctypes.get_errno()))
	return result, struct.unpack_from(layout, attr)

cgroup = os.open('/sys/fs/cgroup', os.O_RDONLY | os.O_DIRECTORY)
programs = (ctypes.c_uint32 * 64)()
_, (*_, count) = call_packet_filter(BPF_PROG_QUERY, 'IIIIQI', cgroup,
	BPF_CGROUP_DEVICE, 0, 0, ctypes.addressof(programs), len(programs))

for program in programs[:count]:
	descriptor, _ = call_packet_filter(BPF_PROG_GET_FD_BY_ID, 'I', program)
	call_packet_filter(BPF_PROG_DETACH, 'IIII', cgroup, descriptor, BPF_CGROUP_DEVICE, 0)
EOF
}

# Replaces Docker's /dev with the VM's devtmpfs.
mount_device_nodes() {
	local HX_MOUNT_ HX_TARGET_
	mkdir -p /run/dev
	mount -t devtmpfs devtmpfs /run/dev

	for HX_MOUNT_ in $(awk '$5 ~ "^/dev/" {print $5}' /proc/self/mountinfo); do
		HX_TARGET_="/run/dev${HX_MOUNT_#/dev}"
		[ -e "$HX_TARGET_" ] || mkdir -p "$HX_TARGET_"
		mount --move "$HX_MOUNT_" "$HX_TARGET_"
	done

	ln -sfn /proc/self/fd /run/dev/fd
	ln -sfn /proc/self/fd/0 /run/dev/stdin
	ln -sfn /proc/self/fd/1 /run/dev/stdout
	ln -sfn /proc/self/fd/2 /run/dev/stderr

	mount --move /run/dev /dev
}

# The VM's modules are on one of its read-only disks.
mount_kernel_modules() {
	local HX_DISK_ HX_VERSION_
	HX_VERSION_=$(uname -r)
	mkdir -p /run/vm-modules "/lib/modules/$HX_VERSION_"

	for HX_DISK_ in /sys/block/*; do
		[ "$(cat "$HX_DISK_/ro")" = 1 ] || continue
		mount -o ro "/dev/${HX_DISK_##*/}" /run/vm-modules 2>/dev/null || continue
		if [ -f "/run/vm-modules/$HX_VERSION_/modules/modules.dep" ]; then
			mount --bind "/run/vm-modules/$HX_VERSION_/modules" "/lib/modules/$HX_VERSION_"
			return
		fi
		umount /run/vm-modules
	done

	echo "error: The modules for kernel $HX_VERSION_ were not found on the VM's disks." >&2
	exit 1
}

load_host_controller() {
	local HX_CONTROLLER_
	modprobe vhci-hcd

	mount -o remount,rw /sys
	for HX_CONTROLLER_ in /sys/devices/platform/vhci_hcd.*; do
		chgrp plugdev "$HX_CONTROLLER_/attach" "$HX_CONTROLLER_/detach"
		chmod g+w "$HX_CONTROLLER_/attach" "$HX_CONTROLLER_/detach"
	done
	install -d -g plugdev -m 2775 /var/run/vhci_hcd
}

# A WireGuard interface in a network namespace of its own, where the user has
# NET_ADMIN.
load_network_modules() {
	modprobe wireguard
}

# A udev rule gives the attached devices to plugdev.
start_device_manager() {
	local HX_CONTROLLER_
	SYSTEMD_LOG_LEVEL=notice /usr/lib/systemd/systemd-udevd --daemon

	for HX_CONTROLLER_ in /sys/devices/platform/vhci_hcd.*; do
		udevadm trigger --action=add --parent-match="$HX_CONTROLLER_"
	done
	udevadm settle
}

run_without_privileges() {
	export HOME=/home/t
	exec setpriv --reuid=t --regid=t --init-groups \
		--inh-caps=-sys_admin,-sys_module --bounding-set=-sys_admin,-sys_module bash
}

main() {
	lower_address_randomization

	if can_attach_devices; then
		name_windows_address
		write_wifi_script
		remove_device_filter
		mount_device_nodes
		mount_kernel_modules
		load_host_controller
		load_network_modules
		start_device_manager
	fi

	run_without_privileges
}

main
