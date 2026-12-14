#!/usr/bin/env bash
# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Install userland GPU files (libdrm, RADV) on a RenkuOS test machine as
# non-packaged files, over ssh.
#
#   tools/userland-install.sh copy <stage> [host]   copy a staged tree there, check its sums
#   tools/userland-install.sh install [host]        put the copied files in place
#   tools/userland-install.sh check [host]          compare the installed files with the sums
#   tools/userland-install.sh remove [host]         delete exactly the files installed
#
# <stage> is laid out as /boot/system/non-packaged is (lib/, data/, add-ons/), with a
# SHA256SUMS of its regular files; symbolic links are copied as they are. <host> is an ssh
# host alias; it defaults to RENKU_TEST_HOST from tools/local.conf.
#
# install refuses to replace a file that is there with other contents: it only adds. Booting
# with "Disable user add-ons" leaves non-packaged libraries out of the search path
# (runtime_loader.cpp, search_path_for_type), so the files can be switched off without them.
set -euo pipefail
. "$(dirname "$0")/common.sh"

cmd=${1:-}
case $cmd in
	copy) stage=${2:-}; [ -d "$stage" ] || die "copy needs a stage directory"; hostArg=${3:-} ;;
	install|check|remove) hostArg=${2:-} ;;
	-h|--help|"") sed -n '6,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
	*) die "unknown command $cmd" ;;
esac
load_conf
host=${hostArg:-${RENKU_TEST_HOST:-}}
[ -n "$host" ] || die "no host given and RENKU_TEST_HOST is not set"

remoteStage='$HOME/userland-stage'  # expanded on the test machine
target=/boot/system/non-packaged

remote() {
	ssh "$host" "remoteStage=$remoteStage target=$target bash -s" <<< "set -eu; $1"
}

case $cmd in
copy)
	[ -f "$stage/SHA256SUMS" ] || die "$stage has no SHA256SUMS"
	remote '[ ! -e "$remoteStage/INSTALLED" ] || { echo "files are installed: remove them first"; exit 1; }
		rm -rf "$remoteStage" && mkdir -p "$remoteStage"'
	tar -C "$stage" -cf - . | ssh "$host" "tar -C $remoteStage -xf -"
	remote 'cd "$remoteStage" && sha256sum -c --quiet SHA256SUMS && echo "copied, sums OK"'
	;;
install)
	remote '
		cd "$remoteStage"
		[ -f SHA256SUMS ] || { echo "nothing copied"; exit 1; }
		[ ! -e INSTALLED ] || { echo "already installed (remove first)"; exit 1; }
		sha256sum -c --quiet SHA256SUMS
		files=$(find . \( -type f -o -type l \) ! -name SHA256SUMS | sed "s|^\./||" | sort)
		# Refuse to replace anything different that is already there.
		for f in $files; do
			t="$target/$f"
			if [ -L "$f" ]; then
				if [ -e "$t" ] || [ -L "$t" ]; then
					[ -L "$t" ] && [ "$(readlink "$t")" = "$(readlink "$f")" ] \
						|| { echo "refused: $t is there and differs"; exit 1; }
				fi
			elif [ -e "$t" ]; then
				cmp -s "$f" "$t" || { echo "refused: $t is there and differs"; exit 1; }
			fi
		done
		for f in $files; do
			mkdir -p "$target/$(dirname "$f")"
			cp -P "$f" "$target/$f"
			echo "$target/$f"
		done > INSTALLED
		cat INSTALLED
	'
	;;
check)
	remote '
		cd "$remoteStage"
		[ -f INSTALLED ] || { echo "not installed"; exit 1; }
		while read -r t; do [ -e "$t" ] || { echo "missing: $t"; exit 1; }; done < "$remoteStage/INSTALLED"
		cd "$target"
		sha256sum -c --quiet "$remoteStage/SHA256SUMS" || exit 1
		echo "installed files match"
	'
	;;
remove)
	remote '
		[ -f "$remoteStage/INSTALLED" ] || { echo "not installed"; exit 1; }
		while read -r t; do rm -f "$t" && echo "removed $t"; done < "$remoteStage/INSTALLED"
		rm -f "$remoteStage/INSTALLED"
	'
	;;
esac
