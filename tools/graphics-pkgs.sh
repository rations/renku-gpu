#!/usr/bin/env bash
# Check or install the graphics packages of docs/SETUP.md on a RenkuOS machine, over ssh.
#
#   tools/graphics-pkgs.sh check <host>     compare the installed versions with the table
#   tools/graphics-pkgs.sh install <host>   copy them from GRAPHICS_PKGS_FROM and install
#
# <host> is an ssh host alias; it defaults to RENKU_TEST_HOST from tools/local.conf.
set -euo pipefail
. "$(dirname "$0")/common.sh"

cmd=${1:-}
case $cmd in
	check|install) ;;
	-h|--help|"") sed -n '2,7p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
	*) die "unknown command $cmd" ;;
esac
load_conf
host=${2:-${RENKU_TEST_HOST:-}}
[ -n "$host" ] || die "no host given and RENKU_TEST_HOST is not set"

# name and version from the table in docs/SETUP.md: rows like | `mesa` | 26.3.1-5 | ... |
pkgs=$(sed -n 's/^| `\([a-z_0-9]*\)` | \([0-9][0-9.]*-[0-9]*\) |.*/\1 \2/p' "$REPO_DIR/docs/SETUP.md")
[ -n "$pkgs" ] || die "no package table in docs/SETUP.md"

# Activated packages are files named <name>-<version>-<arch>.hpkg in /boot/system/packages.
installed=$(ssh "$host" 'ls /boot/system/packages') || die "ssh $host failed"

check() {
	local bad=0 name ver
	while read -r name ver; do
		if grep -qE "^${name}-${ver}-(x86_64|any)\.hpkg$" <<< "$installed"; then
			echo "ok       $name $ver"
		else
			have=$(grep -E "^${name}-[0-9][^-]*-[0-9]+-(x86_64|any)\.hpkg$" <<< "$installed" | head -1)
			echo "WRONG    $name: want $ver, have ${have:-nothing}"
			bad=1
		fi
	done <<< "$pkgs"
	return $bad
}

if [ "$cmd" = check ]; then
	check && echo "$host: all graphics packages present" || { echo "$host: see above (docs/SETUP.md)"; exit 1; }
	exit 0
fi

src=${GRAPHICS_PKGS_FROM:-}
[ -n "$src" ] || die "GRAPHICS_PKGS_FROM is not set in tools/local.conf"
files=()
while read -r name ver; do
	f=$name-$ver-x86_64.hpkg
	[ "$name" = vulkan_headers ] && f=$name-$ver-any.hpkg
	files+=("$f")
done <<< "$pkgs"

echo "$host: pkgman's states before this install (roll back by booting one of them):"
ssh "$host" 'ls -d /boot/system/packages/administrative/state_* 2>/dev/null | tail -3'

stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
for f in "${files[@]}"; do
	if [[ $src == *:* ]]; then scp -q "$src/$f" "$stage/" || die "can't copy $src/$f"
	else cp "$src/$f" "$stage/" || die "can't copy $src/$f"; fi
done
ssh "$host" 'mkdir -p /tmp/graphics-pkgs'
scp -q "$stage"/*.hpkg "$host:/tmp/graphics-pkgs/"
remote_files=$(printf '/tmp/graphics-pkgs/%s ' "${files[@]}")
ssh "$host" "pkgman install -y $remote_files"
installed=$(ssh "$host" 'ls /boot/system/packages')
check
