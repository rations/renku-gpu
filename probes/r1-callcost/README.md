# r1-callcost: what a GPU call costs, and what the scheduler adds to it

Small programs that measure the time around the driver, to find where a game's frame time
goes. None of them loads the GPU for more than a few seconds.

| Program | Runs on | Measures |
|---|---|---|
| `callcost.c` | RenkuOS, Linux | the cost of single Vulkan calls (submit, wait, sparse binds, memory, maps), alone or beside other threads (`-b spin:12`) |
| `threadtimes.c` | RenkuOS | user and kernel time of each thread of a running program |
| `threadstates.c` | RenkuOS | how often some threads are running, ready or waiting, sampled |
| `gpuload.c` | RenkuOS | the card's clock, load, power and temperature, once a second |
| `linuxload.py` | Linux | both of those for a program on Linux, from sysfs and `/proc` |
| `linuxcalls.sh` | Linux, root | how many ioctls of each kind each thread makes, counted by the kernel |
| `d3d12cost.cpp` | Wine, Windows | the same as `callcost` through Direct3D 12 |
| `semcost.c` | RenkuOS, no GPU | how long two threads take to hand a turn to and fro beside busy threads, and the rhythm of the slow turns |
| `starvecost.c` | RenkuOS, no GPU | whether busy low priority threads still run beside many such pairs |
| `cpuclock.c` | RenkuOS, Linux, no GPU | the clock a core really runs at, steady and in short bursts |
| `wakelate.c` | RenkuOS, Linux, no GPU | how late a sleeping thread runs after a wake, alone or beside threads that work in bursts |
| `framedips.py` | anywhere | where a game's frame rate dipped, from Wine's `+timestamp,+fps` log, and whether the dips keep a beat |
| `bfslog.c` | RenkuOS, no GPU | how full a BFS volume's journal is, and how long small file operations wait while it fills |

Build: `make` for `callcost`; the RenkuOS ones with `gcc -O2 -Wall -o semcost semcost.c`; the
build line of `d3d12cost.cpp` is
`x86_64-w64-mingw32-g++ -O2 -o d3d12cost.exe d3d12cost.cpp -ld3d12 -ldxgi -luser32 -static-libgcc -static-libstdc++`.

## Found with them, 2026-12-22

**RenkuOS wakes threads that sleep briefly and often at ever lower priorities.** At hrev60072+3426
(`renkuos` `5e6e94a9e7`), each sleep before the end of a quantum adds one to
`fAdditionalPenalty` (`src/system/kernel/scheduler/scheduler_thread.h:375-378`), and the
effective priority is lowered by that count modulo the priority
(`scheduler_thread.cpp:345-346`). About one wake in ten of a priority 10 thread then waits for
other threads' quanta, 2.5 to 7 ms. The driver's workqueue threads sleep and wake like this for
every GPU job.

`semcost 12 2000` in a KVM virtual machine with 12 CPUs, mean of a round:

| The pair beside 12 busy threads | Stock, 1 run | Fixed, 2 runs |
|---|---|---|
| at the same priority | 1038 us | 17 and 18 us |
| busy threads below it | 500 us | 27 and 18 us |
| at urgent display priority | 607 us | 26 and 22 us |
| at real-time priority (no penalty there) | 28 us | 29 and 19 us |

The slow rounds came every 9 or 10 rounds at priority 10 and every 19 or 20 at priority 20,
which is what the count modulo the priority gives.

The cost of the fix: with `starvecost 24 12 5` the busy threads at priority 5 had 9.6 CPUs
together before and 6.0 and 6.4 after, and their longest wait went from 18 ms to 168 and 111 ms.

On real hardware, an RX 9060 XT (1002:7590) with a Ryzen 5 5600X, same RenkuOS build, amdgpu
driver and RADV, only the kernel changed; everything beside 12 busy threads:

| | Stock | Fixed |
|---|---|---|
| hand-over, busy threads at the same priority (`semcost`, 1 run each) | 1035 us | 5 us |
| GPU submit and wait (`callcost round`, 3 runs each) | 558, 645, 1179 us | 68, 72, 118 us |
| 256 sparse binds (`callcost sparse`) | 215 to 307 ms | 30 ms, 1 run |

With nothing beside it, submit and wait takes 48 to 51 us on both kernels, and 256 sparse binds
take 23 to 30 ms.

## In a game: where the frame time goes, 2026-12-22

Way of the Hunter 2 (Direct3D 12, vkd3d-proton 3.2) on the RX 9060 XT and Ryzen 5 5600X,
1920x1080, the same graphics settings, one run each. RenkuOS hrev60072+3426 with the fixed
scheduler, RADV 26.3.1; Linux 7.1.8, RADV 26.1.6, another build of Wine.

| | RenkuOS, start | RenkuOS, tutorial | RenkuOS, open world | Linux, open world |
|---|---|---|---|---|
| frames per second | 50 | 43 | 26 | 60, probably held by the display |
| queue thread, kernel time | 36% | 58% | 59 to 72% | 17% |
| the same, for each frame | 7 ms | 13 ms | 23 to 26 ms | 3 ms |
| card's load and clock | 82 to 87%, 1.84 GHz | 59%, 1.83 GHz | 50 to 60%, 1.6 to 1.8 GHz | 86%, 3.29 GHz |

On Linux at 40 to 60% load the clock is 1.24 to 1.77 GHz too: a low clock at a low load is the
card's own choice.

`linuxcalls.sh`, 10 seconds on Linux: the two queue threads submit 23,119 and 11,883 times (39
and 20 a frame), one thread asks `AMDGPU_INFO` 405,966 times, and `GEM_VA` is called 5 times: the
game doesn't change the card's page tables while it plays. (Mapping memory for the processor is another
call, which this doesn't count; see *What a mapping costs* below.)

`callcost` on the same card, 2 runs each, nothing beside it:

| | RenkuOS | Linux |
|---|---|---|
| empty submission | 14.7 us | 9 to 10 us |
| with 4,096 exportable allocations in the list | 1.51 ms | 2.51 ms |
| 256 command buffers | 0.30 ms | 0.68 to 0.69 ms |
| submit and wait | 48 to 51 us | 42 to 44 us |
| 256 sparse binds | 29.4 to 29.9 ms | 14.0 to 14.1 ms |
| with 3 imported host buffers of 8 MiB | 166 and 177 us | not run |

The last row is what differs in the game: on RenkuOS a window's frames are imported host memory,
RADV lists it in every submission, and amdgpu looks up each of its pages every time
(`amdgpu_cs.c:902-924`), each under one spinlock of the layer.

### With the lookup gone, 2026-12-22

The driver's patch 0007 looks a userptr's pages up once and again only when its notifier's sequence
has moved. The same card and system, `callcost hostptr`, 2 runs:

| imported host buffers of 8 MiB | before | after |
|---|---|---|
| 1 | 61 to 66 us | 18 to 19 us |
| 2 | 115 us | 17 us |
| 3 | 166 to 177 us | 17 to 21 us |
| 4 | 227 to 250 us | 18 to 21 us |

The other tests (`submit`, `lists`, `query`, `round`) are as they were. In the game, one run of about 9
minutes, roughly the same place and the same settings (the place was judged by the person playing):

| | before | after |
|---|---|---|
| frames per second | 26 | 27 to 30 |
| queue thread, kernel time | 59 to 72% | 38% |
| the same, for each frame | 23 to 26 ms | 13 ms |
| queue thread running | 65% | 42% |
| card's load and clock | 50 to 60%, 1.6 to 1.8 GHz | 55%, 1.9 GHz |

The run ended with exit code 0, no fault, no amdgpu error; the hottest reading was 66 °C. The queue
thread no longer limits the game: no thread sampled runs more than 42% of the time, and all of them mostly
wait. wineserver runs 21% of the time. Under Wine 12.0~rc2 REVISION 5 every sleep and wake of
`WaitOnAddress`, SRW locks and condition variables is a wineserver request on RenkuOS (Wine's futexes are
for Linux and macOS), which is the next thing to change. The 13 ms that are left, against 3 ms on
Linux, are not explained yet.

### What a mapping costs, 2026-12-22 to 23

The driver was made to count its DRM calls and the time in them (`call_times true` in its settings). In
the game the queue thread spent about 15 ms of kernel time a frame, but only about 3 ms of it in DRM
calls. `strace` on that thread for 5 seconds showed the rest, in calls the counters don't cover:

| call | times in 5 s | average |
|---|---|---|
| map a buffer (`GPU_DRM_MAP`) | 248 | 5,638 us |
| unmap a buffer (`GPU_DRM_UNMAP`) | 248 | 540 us |

The game had 25,807 graphics mappings. At each new one the driver looked up the area of every existing
one, to forget those that `exec()` had deleted. Mesa's overlay (the frame rate display the runs were
measured with) maps and unmaps two buffers each frame, so the display itself cost about 11 ms a frame.

`exec()` and a team's end delete all of a team's areas in one step, and a program can't delete these areas
itself, so the driver now looks at the oldest mapping only, and at all of them if that one is gone. An
unmap finds its mapping in a hash table, in the driver and in the `gpu` module, not by a search.

`callcost remap`, the same card and system (hrev60072+3426), one run before and one after:

| other mappings | map, before | map, after | unmap, before | unmap, after |
|---|---|---|---|---|
| 0 | 5.6 us | 6.6 us | 3.6 us | 3.7 us |
| 1,024 | 114 us | 8.4 us | 19 us | 4.1 us |
| 4,096 | 436 us | 16 us | 63 us | 4.9 us |
| 16,384 | 1,868 us | 42 us | 231 us | 5.9 us |

After the change the kernel's part of a map is 6 us in every row; the rest is user time, which was there
before too. Allocating and mapping one more buffer, on average between 4,096 and 16,384, went from
1,302 to 141 us. 93 us of that is still kernel time and still grows with the number: not looked into yet.

`node_execmap` (the driver's `tests/renkuos`), 2,000 mappings, 2 runs before and 2 after: one map and
unmap 275 to 287 us before, 7.7 to 8.4 us after. Its checks passed in all four runs: `exec()` with
mappings, data kept, wrong and repeated unmaps refused, nothing left over. The game with the
change is below.

### The game with cheap mappings, 2026-12-23

One run of about 9 minutes, the same place and settings, exit code 0, no amdgpu error, hottest reading
65 °C. The person playing saw 27 to 30 frames per second, **as before the change**; loading screens stall
less, and take almost as long as on Linux, where they stall a little too.

- The queue thread's kernel time went from 46% to 10%. It wasn't what limits the frame rate here. It now
  sleeps about 6 ms a frame in `SYNCOBJ_WAIT`, and waits about 79% of the time in all.
- The clock is not the cause: `cpuclock` beside the game shows 4.58 GHz steady, 4.52 in bursts of 0.7 ms
  and 4.07 in bursts of 70 us, though RenkuOS finds no cpufreq module for this processor.
- All threads together use 234% user time at about 29 frames per second; Linux used 228% at 60, not
  certainly at the same place.
- The game's workers are "ready" but not running 7 to 11% of the time while they run 14 to 20%, with three
  quarters of the processor idle.

`wakelate` on the same machine, 300 wakes a row, in us (the range over the five sleep lengths and 2 runs
beside the game, 1 run alone, 2 beside the artificial load):

| | median | 90% | 99% | longest |
|---|---|---|---|---|
| beside the game | 3 to 6 | 4 to 187 | 19 to 4,057 | 39 to 7,229 |
| game closed | 2 to 3 | 3 | 3 | 3 to 37 |
| game closed, 8 threads in bursts beside it | 3 | 3 | 3 to 260 | 9 to 348 |

So late wakes come with the game's load and not with the artificial one. What in the game causes them, and
whether they limit the frame rate, is not known. The test's threads have normal priority, so threads of the
game with a higher one may simply go first; the machine also runs the scheduler change measured above,
and has not been compared with the stock scheduler in this.

Another lead, read in the source and not measured by itself: the RenkuOS window surface in Mesa waits for the
GPU to finish the frame, and then for the display's slot, inside `vkQueuePresentKHR`
(`wsi_common_renku.cpp`, `wsi_renku_swapchain_queue_present`), on the thread that submits the next frame's work.

### Late wakes: the scheduler, 2026-12-23

A woken thread went back to its last core even if that was busy and others were idle, and cores don't take
threads from each other. It takes more threads than cores to see it: `wakelate 300 36 10`, 36 threads that
each use 10% of a core. The stock kernel has it (seen in the virtual machine). The fix, a second scheduler
change on top of the one above, uses an idle core then. In us, the range over the five sleep lengths:

| | 90%, before | 90%, after | 99%, before | 99%, after |
|---|---|---|---|---|
| virtual machine, 12 CPUs, 2 runs each | 7 to 275 | 11 to 45 | 337 to 662 | 22 to 99 |
| Ryzen 5 5600X, 1 run before, 2 after | 3 to 248 | 2 to 3 | 346 to 603 | 3 to 206 |

"Before" on the Ryzen is with the first scheduler change. In the game, the same place, 1 run: 34 to 36
frames per second instead of 27 to 30, and the start screen 59 to 60. Hottest reading so far 68 °C.

### What the threads wait for then

`strace` for 5 s each, at the spot:

- **The main thread** waits for wineserver 1,937 times, 0.85 ms at the median: it looks for something, sleeps
  about 1 ms and looks again. It isn't what holds the frame up.
- **A worker thread** waited 33,603 times for one mutex, 1.03 s of the 5, and spent 0.32 s more waking others that
  wait for it. The mutex is in `libVkLayer_MESA_overlay.so`: the layer looks its objects up in one table under
  one lock (`src/vulkan/overlay-layer/overlay.cpp:231-266`, Mesa 26.3.1), for every draw, dispatch and pipeline
  bind on every thread.

So the display the frame rate was read from lowers it. The runs on Linux had the layer too, so its cost there is in
those numbers as well, though not necessarily as large. The next section has the
frame rate without it.

### Without the overlay, 2026-12-23

The same place, driver, kernel and settings, 1 run, the frames counted by Wine (`WINEDEBUG=+fps`):

| | with the overlay | without |
|---|---|---|
| frames per second | 34 to 36 | median 61, 10% below 59, lowest 50 (80 readings of 1.5 s) |
| card's load, clock and power | 53%, 1.8 to 1.9 GHz, 46 W | 85%, 2.0 to 2.1 GHz, 63 W |
| a worker thread's kernel time | 6.5% | 1.4% |

The hottest reading at that point was 72 °C (the card's memory). The game wasn't run without the overlay before the
driver and scheduler changes, so what they give without it isn't known. Frame rates in the sections above were all
read with the overlay.

The whole session, played without the overlay (one run, about 24 minutes, ended by the player, exit code 0): median 60.8
frames per second over 899 readings of 1.5 s, loading and menus included; the slowest 5% were at 51.5 or below. From
minute 4 to 22, the lowest reading in each two minutes was 39 to 50. Hottest reading 72 °C (the card's memory), no
driver errors in the syslog. The player reported that it worked well.
