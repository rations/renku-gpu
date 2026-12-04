#!/usr/bin/env bash
# Print an AMD card's IP discovery table, as amdgpu publishes it in sysfs, from a Linux
# machine over ssh. Read-only, and needs no root.
#
#   tools/amd-ip-discovery.sh <host>
#
# <host> is an ssh host alias; it defaults to RENKU_AMD_OTHER_OS from tools/local.conf.
# One line per IP instance: die/block/instance, hw_id, major.minor.revision, harvest.
# The files are amdgpu's ip_discovery directory (Linux amdgpu_discovery.c, R3 §6).
set -euo pipefail
. "$(dirname "$0")/common.sh"

case ${1:-} in -h|--help) sed -n '2,9p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;; esac
load_conf
host=${1:-${RENKU_AMD_OTHER_OS:-}}
[ -n "$host" ] || die "no host given and RENKU_AMD_OTHER_OS is not set"

ssh "$host" 'sh -s' <<'EOF'
uname -sr
for dev in /sys/bus/pci/devices/*; do
	[ "$(cat "$dev/vendor")" = 0x1002 ] && [ -d "$dev/ip_discovery" ] || continue
	echo "device $(basename "$dev") $(cat "$dev/vendor"):$(cat "$dev/device") rev $(cat "$dev/revision")"
	for inst in "$dev"/ip_discovery/die/*/*/*; do
		[ -f "$inst/major" ] || continue
		echo "${inst#*/die/} hw_id=$(cat "$inst/hw_id")" \
			"v=$(cat "$inst/major").$(cat "$inst/minor").$(cat "$inst/revision")" \
			"harvest=$(cat "$inst/harvest")"
	done
done
EOF
