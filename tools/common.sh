# Sourced by the tools. Finds the repository and reads tools/local.conf.

REPO_DIR=$(cd "$(dirname "$0")/.." && pwd)
LOCAL_CONF="$REPO_DIR/tools/local.conf"

die() { echo "$(basename "$0"): $*" >&2; exit 1; }

load_conf() {
	[ -f "$LOCAL_CONF" ] || die "no tools/local.conf: copy tools/local.conf.example and edit it"
	# shellcheck disable=SC1090
	. "$LOCAL_CONF"
}
