#!/usr/bin/env bash
# Clone the reference sources listed in docs/SOURCES.md into $REFS_DIR, at their pins.
#
#   tools/fetch-refs.sh [name...]           clone what is missing, check what is there
#   tools/fetch-refs.sh --dry-run [name...] say what would be done, change nothing
#   tools/fetch-refs.sh --check [name...]   list sources with something newer upstream
#   tools/fetch-refs.sh --update name...    move a branch-pinned clone to its new pin
#
# Clones are shallow and blobless, with the sparse paths of SOURCES.md checked out.
# A clone that exists is never changed, except by --update, and only for sources pinned to
# a commit on a branch (AGENTS.md §2). REFS_DIR and SOURCES_FILE in the environment override
# tools/local.conf and docs/SOURCES.md (for tests).
set -euo pipefail
. "$(dirname "$0")/common.sh"

mode=fetch
case "${1:-}" in
	--dry-run) mode=dry; shift ;;
	--check) mode=check; shift ;;
	--update) mode=update; shift; [ $# -gt 0 ] || die "--update needs source names" ;;
	-h|--help) sed -n '2,/^set /{/^#/p}' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
	-*) die "unknown option $1" ;;
esac
wanted=("$@")

env_refs=${REFS_DIR:-}
load_conf
[ -z "$env_refs" ] || REFS_DIR=$env_refs   # REFS_DIR in the environment wins
[ -n "${REFS_DIR:-}" ] || die "REFS_DIR is not set in tools/local.conf"
SOURCES_FILE=${SOURCES_FILE:-$REPO_DIR/docs/SOURCES.md}
[ -f "$SOURCES_FILE" ] || die "no $SOURCES_FILE"

# The table: the lines between the markers, without the code fence, comments and blanks.
table=$(sed -n '/<!-- sources:begin -->/,/<!-- sources:end -->/p' "$SOURCES_FILE" |
	grep -vE '^(<!--|```|[[:space:]]*#|[[:space:]]*$)' || true)
[ -n "$table" ] || die "no sources between the markers in $SOURCES_FILE"

is_sha() { [[ $1 =~ ^[0-9a-f]{40}$ ]]; }
same_url() { [ "${1%.git}" = "${2%.git}" ]; }

selected() {
	[ ${#wanted[@]} -eq 0 ] && return 0
	local w; for w in "${wanted[@]}"; do [ "$w" = "$1" ] && return 0; done
	return 1
}

# The commit a pin names in an existing clone, or nothing if the clone doesn't know it.
pin_commit() { # dir pin
	if is_sha "$2"; then echo "$2"
	else git -C "$1" rev-parse -q --verify "refs/tags/$2^{commit}" 2>/dev/null || true; fi
}

clone() { # name dir url pin follow sparse
	local name=$1 d=$2 url=$3 pin=$4 follow=$5 sparse=$6 args=() commit
	args=(clone -q --filter=blob:none --depth 1 --no-checkout)
	[ "$sparse" = - ] || args+=(--sparse)
	if is_sha "$pin"; then
		[[ $follow == branch:* ]] && args+=(--branch "${follow#branch:}")
	else
		args+=(--branch "$pin")
	fi
	git "${args[@]}" "$url" "$d"
	if is_sha "$pin" && [ "$(git -C "$d" rev-parse HEAD)" != "$pin" ]; then
		git -C "$d" fetch -q --depth 1 origin "$pin"
		commit=$pin
	else
		commit=$(git -C "$d" rev-parse 'HEAD^{commit}')
	fi
	git -C "$d" checkout -q --detach "$commit"
	# shellcheck disable=SC2086
	[ "$sparse" = - ] || git -C "$d" sparse-checkout set --cone ${sparse//,/ }
	echo "$name: cloned $url at $pin into $d"
}

newest() { # url follow
	case $2 in
	tags:*) git ls-remote --tags --refs "$1" | sed 's|.*refs/tags/||' |
		grep -E "${2#tags:}" | sort -V | tail -1 ;;
	branch:*) git ls-remote "$1" "refs/heads/${2#branch:}" | cut -f1 ;;
	*) echo "?" ;;
	esac
}

status=0
found=()
while read -r name dir url pin follow sparse; do
	selected "$name" || continue
	found+=("$name")
	d=$REFS_DIR/$dir
	case $mode in
	check)
		n=$(newest "$url" "$follow")
		if [ -z "$n" ]; then echo "$name: could not read $url"; status=1
		elif [ "$n" = "$pin" ]; then echo "$name: $pin is the newest"
		else echo "$name: pinned $pin, upstream has $n"; fi
		continue ;;
	esac
	if [ ! -e "$d" ]; then
		if [ "$mode" = fetch ]; then clone "$name" "$d" "$url" "$pin" "$follow" "$sparse"
		elif [ "$mode" = dry ]; then echo "$name: would clone $url at $pin into $d (sparse: $sparse)"
		else echo "$name: $d is missing; run without --update to clone it"; status=1; fi
		continue
	fi
	git -C "$d" rev-parse --git-dir >/dev/null 2>&1 || { echo "$name: $d exists but is not a git clone"; status=1; continue; }
	origin=$(git -C "$d" remote get-url origin 2>/dev/null || true)
	same_url "$origin" "$url" || { echo "$name: $d is a clone of $origin, not $url"; status=1; continue; }
	head=$(git -C "$d" rev-parse HEAD)
	want=$(pin_commit "$d" "$pin")
	if [ "$head" = "$want" ]; then echo "$name: present at $pin in $d"; continue; fi
	if [ "$mode" = update ] && [[ $follow == branch:* ]] && is_sha "$pin"; then
		[ -z "$(git -C "$d" status --porcelain)" ] || { echo "$name: $d has local changes; not moved"; status=1; continue; }
		# A commit the clone already has is not fetched again: a --depth 1 fetch would mark it
		# shallow and hide the history fetched for counting builds (R4 §11).
		git -C "$d" cat-file -e "$pin^{commit}" 2>/dev/null || git -C "$d" fetch -q --depth 1 origin "$pin"
		git -C "$d" checkout -q --detach "$pin"
		echo "$name: moved $d from ${head:0:12} to $pin"
		continue
	fi
	if [ -z "$want" ]; then
		echo "$name: $d is at ${head:0:12}, and doesn't know the tag $pin"
	elif [[ $follow == branch:* ]]; then
		echo "$name: $d is at ${head:0:12}, pin is $pin; tools/fetch-refs.sh --update $name moves it"
	else
		echo "$name: $d is at ${head:0:12}, not $pin; a new version gets a new clone (AGENTS.md §2)"
	fi
	status=1
done <<< "$table"

for w in "${wanted[@]}"; do
	printf '%s\n' "${found[@]}" | grep -qx -- "$w" || { echo "$w: not in $SOURCES_FILE"; status=1; }
done
exit $status
