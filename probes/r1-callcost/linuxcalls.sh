#!/bin/sh
# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Linux only, run as root: counts for some seconds which ioctls each thread
# makes, with the kernel's own histogram triggers (tracefs), then removes them
# again. It mounts tracefs if it isn't mounted, and unmounts it at the end.
# Nothing is stopped, and nothing is left switched on.
#
#   sudo sh linuxcalls.sh [seconds] > calls.txt
#
# In the output, cmd is the ioctl's number: 0x..6444 is DRM_IOCTL_AMDGPU_CS,
# 0x..6448 GEM_VA (map, unmap and remap); DRM's own numbers are below 0x40.
t=/sys/kernel/tracing
e=$t/events/syscalls/sys_enter_ioctl
h='hist:keys=common_pid.execname,cmd.hex:size=8192'
mounted=
on=

finish() {
	[ -n "$on" ] && echo "!$h" > $e/trigger
	[ -n "$mounted" ] && umount $t
}
trap finish EXIT
trap 'exit 1' INT TERM

if [ ! -d $t/events ]; then
	mount -t tracefs nodev $t || exit 1
	mounted=1
fi
[ -d $e ] || { echo "no $e in this kernel" >&2; exit 1; }
echo "$h" > $e/trigger || exit 1
on=1
sleep "${1:-10}"
cat $e/hist
echo "counted for ${1:-10} s" >&2
