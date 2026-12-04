#!/bin/sh
# P4: one run on the test machine, as root, with the add-on installed.
#
#   run-p4.sh <p4_load> <seconds> <unmask 0|1> <output directory>
#
# Runs the selftest and the entry check, then for <seconds>, all at once:
#   - one floating-point thread per CPU in user space (spin);
#   - two hostile programs calling the add-on, one without and one with a sleep
#     inside the bracket;
#   - 8 kernel threads running the workload, with sleeps inside the bracket;
#   - disk traffic: a 256 MiB file written, synced and read back, in a loop, in
#     the output directory (on the boot disk), removed afterwards.
# Network traffic is driven from the other end of the ssh connection.
# With <unmask> 1 the hostile programs unmask invalid and divide-by-zero, so a
# leak of their state into the add-on's workload would panic the kernel.

set -u
LOAD=$1
SECS=$2
UNMASK=$3
OUT=$4

# Keep the load short: every CPU thread is busy for the whole run (AGENTS.md §6).
case "$SECS" in
	''|*[!0-9]*) echo "seconds must be a number" >&2; exit 2 ;;
esac
if [ "$SECS" -gt 120 ]; then
	echo "at most 120 s per phase; pause between phases" >&2
	exit 2
fi

mkdir -p "$OUT" || exit 2
cd "$OUT" || exit 2

echo "== $(uname -a)" > summary.txt
echo "== start $(date '+%H:%M:%S'), $SECS s, unmask $UNMASK" >> summary.txt
"$LOAD" selftest > selftest.out 2>&1
selftest=$?
"$LOAD" entry > entry.out 2>&1
for f in selftest entry; do
	echo "== $f" >> summary.txt
	cat "$f.out" >> summary.txt
done
if [ "$selftest" -ne 0 ]; then
	echo "== selftest failed: the load was not run" >> summary.txt
	cat summary.txt
	exit 1
fi

(
	end=$(( $(date +%s) + SECS ))
	n=0
	while [ "$(date +%s)" -lt "$end" ]; do
		dd if=/dev/zero of=p4-disk.tmp bs=1048576 count=256 2>/dev/null
		sync
		cat p4-disk.tmp > /dev/null
		n=$((n + 1))
	done
	rm -f p4-disk.tmp
	echo "disk: $n passes of 256 MiB" > disk.out
) &

"$LOAD" spin "$SECS" > spin.out 2>&1 &
"$LOAD" hostile "$SECS" "$UNMASK" 0 > hostile-nosleep.out 2>&1 &
"$LOAD" hostile "$SECS" "$UNMASK" 1000 > hostile-sleep.out 2>&1 &
"$LOAD" kthreads 8 $((SECS * 1000)) 1000 > kthreads.out 2>&1 &
wait

{
	for f in spin hostile-nosleep hostile-sleep kthreads disk; do
		echo "== $f"
		cat "$f.out"
	done
	echo "== end $(date '+%H:%M:%S')"
	fails=$(cat spin.out hostile-nosleep.out hostile-sleep.out kthreads.out \
		| grep -c '^result: FAIL')
	passes=$(cat spin.out hostile-nosleep.out hostile-sleep.out kthreads.out \
		| grep -c '^result: PASS')
	echo "== load results: $passes PASS, $fails FAIL"
} >> summary.txt 2>&1
cat summary.txt
