# r1-callcost: what a GPU call costs, and what the scheduler adds to it

Small programs that measure the time around the driver, to find where a game's frame time
goes. None of them loads the GPU for more than a few seconds.

| Program | Runs on | Measures |
|---|---|---|
| `callcost.c` | RenkuOS, Linux | the cost of single Vulkan calls (submit, wait, sparse binds, memory, maps), alone or beside other threads (`-b spin:12`) |
| `threadtimes.c` | RenkuOS | user and kernel time of each thread of a running program |
| `d3d12cost.cpp` | Wine, Windows | the same as `callcost` through Direct3D 12 |
| `semcost.c` | RenkuOS, no GPU | how long two threads take to hand a turn to and fro beside busy threads, and the rhythm of the slow turns |
| `starvecost.c` | RenkuOS, no GPU | whether busy low priority threads still run beside many such pairs |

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

Not tested yet: the fixed kernel in a game.
