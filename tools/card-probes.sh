#!/bin/bash
# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Runs the probes of a driver step on the test machine, from a folder of
# built files, and brings their output back into that folder.
#
#   tools/card-probes.sh <folder> m0       the gpu module's probe: installs
#                                          gpu_m0test as a non-packaged
#                                          driver, runs gpu_m0probe, removes
#                                          the driver again
#   tools/card-probes.sh <folder> <probe> [args]
#                                          a libdrm probe (check-prime,
#                                          check-submit, ...), with the
#                                          folder's libdrm.so.2 and
#                                          libdrm_amdgpu.so.1
#
# The folder holds the files and their SHA256SUMS; each is checked on the
# machine before it runs. Output: <folder>/<probe>-run<N>.txt, and the
# system log's lines from the run in <folder>/<probe>-run<N>-syslog.txt.
# The gpu module itself is installed by the driver tree's
# tools/install-driver.sh update, with the driver: they go together.
#
# Settings, in tools/local.conf (not tracked): RENKU_TEST_HOST.
set -u
cd "$(dirname "$0")/.."
. tools/local.conf
: "${RENKU_TEST_HOST:?}"
H=$RENKU_TEST_HOST
[ $# -ge 2 ] || { sed -n '7,18p' "$0"; exit 2; }
DIR=$1
PROBE=$2
shift 2
[ -f "$DIR/SHA256SUMS" ] || { echo "no $DIR/SHA256SUMS"; exit 2; }

W=probe_test   # relative: ssh and scp start in the login home folder
A=/boot/home/config/non-packaged/add-ons/kernel
LOG=/boot/system/var/log/syslog
# The ssh shell has no LIBRARY_PATH: the folder's lib first, then the
# system's own order.
LP='$PWD/lib:%A/lib:/boot/home/config/non-packaged/lib:/boot/home/config/lib:/boot/system/non-packaged/lib:/boot/system/lib'

ssh "$H" 'uname -a' || exit 1
ssh "$H" "mkdir -p $W/lib" || exit 1

case "$PROBE" in
m0) FILES="gpu_m0test gpu_m0probe" ;;
*) FILES="$PROBE libdrm.so.2 libdrm_amdgpu.so.1" ;;
esac
for f in $FILES; do
	[ -f "$DIR/$f" ] || { echo "no $DIR/$f"; exit 2; }
	grep -q "  $f\$" "$DIR/SHA256SUMS" || { echo "$f not in SHA256SUMS"; exit 2; }
done
scp -q "$DIR/SHA256SUMS" "$H:$W/" || exit 1
for f in $FILES; do
	case "$f" in
	lib*) dest=lib/$f ;;
	*) dest=$f ;;
	esac
	# Copied to a staged name, then moved: never over a file in use.
	scp -q "$DIR/$f" "$H:$W/$dest.new" && ssh "$H" "mv $W/$dest.new $W/$dest" \
		|| exit 1
	ssh "$H" "cd $W && grep '  $f\$' SHA256SUMS | sed 's#  $f\$#  $dest#' \
		| sha256sum -c --quiet" \
		|| { echo "$f: checksum differs on the machine"; exit 1; }
done

n=1
while [ -e "$DIR/$PROBE-run$n.txt" ]; do n=$((n + 1)); done
OUTFILE="$DIR/$PROBE-run$n.txt"
START=$(ssh "$H" "wc -l < $LOG")

case "$PROBE" in
m0)
	# As the 2026-12-04 runs installed it: the driver in bin/, linked from
	# dev/gpu/; devfs loads it at the first open of /dev/gpu/m0test/0, or a
	# moment after it sees the file, so the node may take a few seconds.
	trap 'ssh "$H" "rm -f $A/drivers/dev/gpu/gpu_m0test $A/drivers/bin/gpu_m0test"' EXIT
	ssh "$H" "mkdir -p $A/drivers/bin $A/drivers/dev/gpu && \
		cp $W/gpu_m0test $A/drivers/bin/gpu_m0test.new && \
		mv $A/drivers/bin/gpu_m0test.new $A/drivers/bin/gpu_m0test && \
		ln -sf ../../bin/gpu_m0test $A/drivers/dev/gpu/gpu_m0test && \
		for i in 1 2 3 4 5 6 7 8 9 10; do \
			[ -e /dev/gpu/m0test/0 ] && break; sleep 1; done; \
		ls -l /dev/gpu/m0test/0" || exit 1
	ssh "$H" "cd $W && ./gpu_m0probe $*" > "$OUTFILE" 2>&1
	status=$?
	;;
*)
	ssh "$H" "cd $W && LIBRARY_PATH=\"$LP\" ./$PROBE $*" > "$OUTFILE" 2>&1
	status=$?
	;;
esac

ssh "$H" "sed -n '$((START + 1)),\$p' $LOG" > "$DIR/$PROBE-run$n-syslog.txt"
tail -3 "$OUTFILE"
echo "$PROBE: exit $status (output: $OUTFILE)"
exit $status
