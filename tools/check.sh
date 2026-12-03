#!/usr/bin/env bash
# Find machine-specific details in tracked files (AGENTS.md §4).
#
#   tools/check.sh            check the tracked files as they are in the work tree
#   tools/check.sh --staged   check what is staged for commit (the pre-commit hook)
#
# It looks for absolute home-directory paths, the ssh hosts and directories set in
# tools/local.conf, and every line of tools/private-words (not tracked: your machine names,
# user name, email), as whole words, ignoring case. Exit 1 if anything is found.
set -euo pipefail
. "$(dirname "$0")/common.sh"
cd "$REPO_DIR"

staged=0
[ "${1:-}" = --staged ] && staged=1

patterns=$(mktemp)
trap 'rm -f "$patterns"' EXIT
# Absolute home directories: Linux, macOS, RenkuOS. "$HOME" as a variable is fine.
printf '%s\n' '/home/[A-Za-z0-9_.-]+' '/Users/[A-Za-z0-9_.-]+' '/boot/home/[A-Za-z0-9_.-]+' \
	'/boot/home$' >> "$patterns"
# RenkuOS's home is /boot/home on every install, so its standard folders name nothing private:
# they are blanked before matching. Anything else under /boot/home is still found.
standard_dirs() { sed -E 's#/boot/home/(config|\.ssh)/#~/\1/#g'; }

if [ -f "$LOCAL_CONF" ]; then
	# Every value set in local.conf, except the defaults copied from the example.
	(
		# shellcheck disable=SC1090
		. "$LOCAL_CONF"
		for v in REFS_DIR RENKU_BUILD_HOST RENKU_TEST_HOST RENKU_NVIDIA_HOST RENKU_AMD_HOST \
			RENKU_NVIDIA_OTHER_OS RENKU_AMD_OTHER_OS GRAPHICS_PKGS_FROM; do
			val=${!v:-}
			[ -n "$val" ] || continue
			grep -qF "\"$val\"" tools/local.conf.example 2>/dev/null && continue
			grep -qE "^#? *$v=$val( |$)" tools/local.conf.example 2>/dev/null && continue
			printf '%s\n' "$val" | sed 's/[][\.*^$+?(){}|]/\\&/g'
		done
	) >> "$patterns"
fi
if [ -f tools/private-words ]; then
	grep -vE '^[[:space:]]*(#|$)' tools/private-words | sed 's/[][\.*^$+?(){}|]/\\&/g' >> "$patterns"
fi

if [ $staged = 1 ]; then
	files=$(git diff --cached --name-only --diff-filter=ACMR)
else
	files=$(git ls-files)
fi

found=0
while IFS= read -r f; do
	[ -n "$f" ] || continue
	[ "$f" = tools/check.sh ] && continue   # it names the patterns it looks for
	if [ $staged = 1 ]; then
		out=$(git show ":$f" | standard_dirs | grep -nEiwf "$patterns" || true)
	else
		[ -f "$f" ] || continue
		out=$(standard_dirs < "$f" | grep -nEiwf "$patterns" || true)
	fi
	if [ -n "$out" ]; then
		found=1
		printf '%s\n' "$out" | sed "s|^|$f:|"
	fi
done <<< "$files"

# Files that must never be tracked.
for f in tools/local.conf tools/private-words CLAUDE.md CLAUDE.local.md START-PROMPT.md; do
	if git ls-files --error-unmatch "$f" >/dev/null 2>&1 ||
	   { [ $staged = 1 ] && git diff --cached --name-only | grep -qx "$f"; }; then
		echo "$f: must not be tracked (.gitignore)"
		found=1
	fi
done

if [ $found = 1 ]; then
	echo "check.sh: machine-specific details above (AGENTS.md §4)" >&2
	exit 1
fi
echo "check.sh: no machine-specific details in $( [ $staged = 1 ] && echo 'the staged files' || echo 'the tracked files')"
