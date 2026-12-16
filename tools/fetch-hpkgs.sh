#!/usr/bin/env bash
# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Download packages from the HaikuPorts repository into a folder on a RenkuOS build host,
# without installing them, so that haikuporter can build a recipe against them. haikuporter
# resolves build requirements from /boot/system/packages and its tree's packages/ folder.
# This leaves the system as it was.
#
#   tools/fetch-hpkgs.sh <host> <dir> <package> ...
#
# A <package> may also be a requirement as haikuporter names it, such as devel:libunibreak:
# the package that provides its highest version in the index is fetched.
# <name>==<version> asks for that version.
#
# For each <package> that is not installed: its version, architecture and SHA-256 are read
# from the repository index pkgman keeps on the host
# (/boot/system/cache/package-repositories/HaikuPorts, through `package_repo list -v`). The
# file is fetched from the repository's base URL (`pkgman list-repos -v`), and its SHA-256
# is checked against the index. A file that fails the check is deleted.
#
# A package that requires its base package at one exact version (`requires: <name>==<v>`,
# as a _devel package does) gets that one fetched too, unless that version is installed. Other
# requirements are left to haikuporter, which names the first one it can't resolve.
set -euo pipefail

[ $# -ge 3 ] || { sed -n '6,20p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
host=$1 dir=$2
shift 2

ssh "$host" "dir='$dir' bash -s $*" <<'EOF'
set -euo pipefail
index=/boot/system/cache/package-repositories/HaikuPorts
base=$(pkgman list-repos -v | awk '/HaikuPorts/ {f = 1} f && /base-url:/ {print $2; exit}')
[ -n "$base" ] || { echo "no HaikuPorts base URL"; exit 1; }
mkdir -p "$dir"
listing=$(mktemp)
package_repo list -v "$index" > "$listing"

# provided-name version package, one line per provides entry (_source packages left out)
provides=$(awk '
	/^\tname: / { n = $2 }
	/^\tprovides: / && n !~ /_source$/ { print $2, ($3 == "=" ? $4 : "0"), n }
' "$listing")
# name version architecture checksum exact-base, one line per package in the index
entries=$(awk '
	/^package-attributes:/ { if (n != "") print n, v, a, c, b; n = v = a = c = ""; b = "-" }
	/^\tname: / { n = $2 }
	/^\tversion: / { v = $2 }
	/^\tarchitecture: / { a = $2 }
	/^\tchecksum: / { c = $2 }
	/^\trequires: [^ ]+==/ { split($2, r, "=="); if (b == "-") b = r[1] "==" r[2] }
	END { if (n != "") print n, v, a, c, b }
' "$listing")
rm -f "$listing"

# installed <name> [<version>]: at that version (without its revision), if one is given
installed() {
	pkgman search -i -D "$1" 2>/dev/null | awk -v p="$1" -v w="${2:-}" '
		NR > 2 && $2 == p { v = $3; sub(/-[0-9]+$/, "", v); if (w == "" || v == w) f = 1 }
		END { exit !f }'
}

fetch() {
	local name=$1 want=${2:-} line v a c b file
	if [[ $name == *==* ]]; then
		want=${name#*==}
		name=${name%%==*}
	fi
	if [[ $name == *:* ]]; then
		# the package providing the highest version of it
		line=$(echo "$provides" | awk -v p="$name" '$1 == p {print $2, $3}' | sort -V \
			| tail -1 | cut -d' ' -f2)
		[ -n "$line" ] || { echo "nothing provides: $name"; return 1; }
		echo "$name: $line"
		name=$line
	fi
	if installed "$name" "$want"; then
		echo "installed: $name${want:+ $want}"
		return 0
	fi
	line=$(echo "$entries" | awk -v p="$name" '$1 == p {print; exit}')
	[ -n "$line" ] || { echo "not in the index: $name"; return 1; }
	read -r _ v a c b <<< "$line"
	if [ -n "$want" ] && [ "${v%-*}" != "$want" ]; then
		echo "the index has $name $v, not $want"
		return 1
	fi
	file="$name-$v-$a.hpkg"
	if [ -f "$dir/$file" ] && echo "$c  $dir/$file" | sha256sum -c --quiet - 2>/dev/null; then
		echo "have: $file"
	else
		rm -f "$dir/$file"
		curl -sSfL -o "$dir/$file" "$base/packages/$file" \
			|| { echo "download failed: $file"; rm -f "$dir/$file"; return 1; }
		if ! echo "$c  $dir/$file" | sha256sum -c --quiet - 2>/dev/null; then
			echo "checksum mismatch, deleted: $file"
			rm -f "$dir/$file"
			return 1
		fi
		echo "fetched: $file"
	fi
	[ "$b" = - ] || fetch "${b%%==*}" "${b#*==}"
}

status=0
for p in "$@"; do
	fetch "$p" || status=1
done
exit $status
EOF
