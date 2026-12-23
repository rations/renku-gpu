#!/usr/bin/env python3
"""framedips: where a game's frame rate dipped, and whether the dips keep a beat.

    framedips.py <wine log> [--skip SECONDS] [--below FPS] [--rate FPS]
                 [--period SECONDS]

The log comes from Wine with WINEDEBUG=+timestamp,+fps, which prints a line
about every 1.5 s. --skip leaves out the start (loading). With --period, it
finds the phase at which the most beats have a dip. For comparison it does the
same with as many dips put at random places, 200 times: that is "by chance".

Copyright 2026, Distributed under the terms of the MIT License.
"""
import argparse
import random
import re

p = argparse.ArgumentParser()
p.add_argument("log")
p.add_argument("--skip", type=float, default=0)
p.add_argument("--below", type=float, default=56)
p.add_argument("--rate", type=float, default=60)
p.add_argument("--period", type=float)
a = p.parse_args()

with open(a.log, errors="replace") as f:
    r = [(float(m[1]), float(m[2])) for m in re.finditer(
        r"^([\d.]+):.*trace:fps:.*approx ([\d.]+)fps", f.read(), re.M)]
if len(r) < 2:
    raise SystemExit("no +fps lines with timestamps")
t0 = r[0][0]
iv = [(s, e, fps) for (s, _), (e, fps) in zip(r, r[1:]) if e - t0 > a.skip]
if not iv:
    raise SystemExit("--skip leaves nothing")
span = sum(e - s for s, e, _ in iv)
print(f"{span:.0f} s, mean {sum((e - s) * f for s, e, f in iv) / span:.1f} FPS, "
      f"longest interval {max(e - s for s, e, _ in iv):.1f} s "
      "(about 1.5 s is normal)")
low = [i for i, x in enumerate(iv) if x[2] < a.below]


def beats(phase):
    t = iv[0][0] + phase
    while t <= iv[-1][1]:
        yield t
        t += a.period


def hits(dips, phase):
    return sum(any(s - .5 <= t <= e + .5 for s, e, _ in dips)
               for t in beats(phase))


def fitted(dips):
    return max((hits(dips, x / 2), x / 2) for x in range(int(a.period * 2)))


phase = None
if a.period:
    dips = [iv[i] for i in low]
    n, phase = fitted(dips)
    shuffled = [fitted([iv[i] for i in random.sample(range(len(iv)), len(low))])[0]
                for _ in range(200)]
    print(f"every {a.period} s: {n} of {len(list(beats(phase)))} beats have a dip; "
          f"by chance {sum(shuffled) / len(shuffled):.1f}, at most {max(shuffled)}")
print(f"{len(low)} dips below {a.below:.0f} FPS:")
for i in low:
    s, e, fps = iv[i]
    on = phase is not None and any(s - .5 <= t <= e + .5 for t in beats(phase))
    print(f"  {e - t0:7.1f} s after the first line  {fps:5.1f} FPS  "
          f"{max(0, (a.rate - fps) * (e - s)):4.0f} frames missed"
          f"{'  on the beat' if on else ''}")
