#!/usr/bin/env python3
# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
"""Linux only: the card's clock, load, power and temperatures, and how busy a
program's threads are, every few seconds. It only reads sysfs and /proc, needs
no root, and never stops or traces the program: the Linux side of gpuload.c
and threadtimes.c.

  linuxload.py <part of its command line> [seconds between] [threads]
"""
import glob
import os
import sys
import time

HZ = os.sysconf("SC_CLK_TCK")


def read(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return "0"


def find(name):
    """The process with that in its command line and the most threads."""
    best = (0, None)
    for d in glob.glob("/proc/[0-9]*"):
        if d != f"/proc/{os.getpid()}" and name in read(d + "/cmdline"):
            try:
                best = max(best, (len(os.listdir(d + "/task")), d))
            except OSError:
                pass
    return best[1]


def times(proc):
    out = {}
    for t in glob.glob(proc + "/task/*"):
        s = read(t + "/stat")
        if ")" not in s:
            continue
        f = s[s.rindex(")") + 2:].split()
        out[os.path.basename(t)] = (int(f[11]), int(f[12]), s[s.index("(") + 1:s.rindex(")")])
    return out


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    step = float(sys.argv[2]) if len(sys.argv) > 2 else 5
    lines = int(sys.argv[3]) if len(sys.argv) > 3 else 5
    hw = [h for h in glob.glob("/sys/class/hwmon/hwmon*") if read(h + "/name") == "amdgpu"][0]
    cpu = [h for h in glob.glob("/sys/class/hwmon/hwmon*") if read(h + "/name") == "k10temp"]
    proc, before, then = None, {}, time.monotonic()
    while True:
        mhz, load, watts = [], [], []
        while time.monotonic() - then < step:
            mhz.append(int(read(hw + "/freq1_input")) / 1e6)
            load.append(int(read(hw + "/device/gpu_busy_percent")))
            watts.append(int(read(hw + "/power1_average")) / 1e6)
            time.sleep(0.5)
        now = time.monotonic()
        n = max(1, len(mhz))
        temps = "/".join(str(int(read(f"{hw}/temp{i}_input")) // 1000) for i in (1, 2, 3))
        ctemp = int(read(cpu[0] + "/temp1_input")) // 1000 if cpu else 0
        print(f"{time.strftime('%H:%M:%S')} card {sum(mhz) / n:.0f} MHz {sum(load) / n:.0f}% "
              f"{sum(watts) / n:.0f} W {temps} C, processor {ctemp} C", flush=True)
        if proc is None or not os.path.isdir(proc):
            proc, before = find(sys.argv[1]), {}
        after = times(proc) if proc else {}
        if before and after:
            k = 100 / HZ / (now - then)
            rows = [((u - before[t][0]) * k, (s - before[t][1]) * k, t, c)
                    for t, (u, s, c) in after.items() if t in before]
            print(f"    all: user {sum(r[0] for r in rows):.0f}% kernel {sum(r[1] for r in rows):.0f}%"
                  f", {len(after)} threads")
            for u, s, t, c in sorted(rows, key=lambda r: -(r[0] + r[1]))[:lines]:
                print(f"    {t:>7} user {u:5.1f} kernel {s:5.1f}  {c}", flush=True)
        before, then = after, now


main()
