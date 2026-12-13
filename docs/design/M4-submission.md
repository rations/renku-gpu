# M4. Submission, sync objects, recovery: design and threats

Plan step C (ARCHITECTURE §10.2, M4): programs submit work to the card's GFX and SDMA queues,
synchronise with timeline sync objects, and a bad submission is reset without taking the
machine down, as RADV needs and as Linux does it. This note comes before the code
(AGENTS.md §9, R9 C15).

Sources: `linux-7.3`, `mesa-26.3.1`, `libdrm-2.4.134`, `linux-firmware-20261124`, and
`renkuos-source` at `c661e7e8` (SOURCES.md). Line numbers are theirs. The layer and the
driver are cited in the driver tree.

**The person chose, 2026-12-14:** descriptors as a kind of the gpu module's own (§3.3), and
counts per team (§3.6), both as recommended.

## 0. In short

- **Submission and sync objects are Linux's, unchanged.** amdgpu's CS, context and job code,
  the GPU scheduler, `dma-fence`, `drm_syncobj.c` and `sync_file.c` are already compiled
  into the add-on (phase 1). A render client reaches them through `drm_ioctl`. This step
  adds what they stand on in RenkuOS, not a second implementation.
- **Descriptors for GPU objects, from the gpu module.** Sync files and sync object
  descriptors become real RenkuOS descriptors. They are a kind of their own: the kernel tells
  a descriptor's kind by its `fd_ops`, as sockets are. They can be inherited, passed over
  Unix sockets, waited on with `poll()`, and closed. RADV needs them even inside one program
  (§1.4).
- **Recovery is Linux's:** a 2 s timeout, then a reset of the one queue (GFX 12 and SDMA 7
  both support it on this card's firmware), with the guilty context refused afterwards. A
  full GPU reset is built but only follows if the queue reset fails.
- **A dead program's queue is bounded as on Linux:** at most a second's wait, then its queued
  jobs are dropped. Today the layer waits for all of them, in whichever thread closes the
  dead team's files (§2.3).
- **Counts on kernel objects per team** (a choice, §3.6): sync objects, contexts and buffer
  lists, as RenkuOS counts ports and semaphores. Linux has none.
- **Closed for now:** PRIME buffer descriptors (Decision 8b, step E), the sync object
  eventfd (RenkuOS has no eventfd), user-mode queues and KFD.

## 1. What Linux does

### 1.1 Submission

- **Contexts and the CS ioctl.** `DRM_AMDGPU_CTX` makes a context; `DRM_AMDGPU_CS` submits
  chunks: IBs, a BO list, dependencies, and sync objects to wait on and signal, binary or
  timeline (R1 §3.2; `radv_amdgpu_cs.c:1778-1855`). Every chunk is copied in with its size
  checked (`amdgpu_cs.c:179-260`); the chunk array and each chunk's data are `kvmalloc`ed,
  refused above `INT_MAX` (the layer's `kvmalloc` keeps that limit, `slab.c:857`).
- **The kernel doesn't read GFX or SDMA command buffers** (R9 §1.7). They run in the
  submitting file's GPU address space; a bad address faults in the VM. GFX 12 raises an
  interrupt for an illegal register access, opcode or instruction
  (`gfx_v12_0.c:5103-5127`), which amdgpu turns into a scheduler fault on that ring
  (`amdgpu_gfx.c:885-901`), so recovery starts at once.
- **The scheduler** queues each context's jobs on an entity, runs them on the ring in an
  ordered workqueue, and arms a timeout per job on the reset domain's workqueue
  (`amdgpu_device.c:2292-2323`). Fences signal from the end-of-pipe interrupt.
- **Already running on the card:** amdgpu's IB tests submit on every ring and wait for the
  fence, 2 s after start (`amdgpu_device.c:3005-3014`, `:4163-4164`). A failed GFX test sets
  `accel_working` to false (`amdgpu_ib.c:516-522`), and libdrm_amdgpu then refuses the
  device (`libdrm-2.4.134/amdgpu/amdgpu_device.c:264-272`). M3's probe opened the device
  (M3 §8), and the log has no "IB test failed" line. So kernel-side submission works on
  GFX, inferred and not seen directly; the M4 probe shows it.

### 1.2 Sync objects

- **`drm_syncobj`:** per-file handles to a fence or a timeline of points. Create, destroy,
  wait (all or any, with an absolute `CLOCK_MONOTONIC` timeout, or for submission), reset,
  signal, timeline signal and wait, query, transfer: all twelve ioctls are
  `DRM_RENDER_ALLOW` (`drm_ioctl.c:718-741`). amdgpu sets `DRIVER_SYNCOBJ` and
  `DRIVER_SYNCOBJ_TIMELINE` (`amdgpu_drv.c:3122-3123`), so both caps read 1.
- **To and from descriptors:** `HANDLE_TO_FD` makes a sync object descriptor
  (`drm_syncobj.c:669-682`) or exports a sync file; `FD_TO_HANDLE` imports either.
  `SYNC_IOC_MERGE` merges two sync files into a third (`sync_file.c:216-264`).
  `AMDGPU_FENCE_TO_HANDLE` can also return a sync file (`amdgpu_cs.c:1620-1633`).
- **Linux's descriptor calls:** `get_unused_fd_flags`, then `fd_install`, or
  `put_unused_fd` on failure, and `fget`. The number must exist before the file is
  installed: merge copies it out first and installs after (`sync_file.c:216-264`).
- **Limits:** none. Sync objects, contexts and buffer lists are allocated up to 32-bit
  handles (`xa_limit_32b`: `drm_syncobj.c:606`, `amdgpu_ctx.c:503`, `amdgpu_bo_list.c:218`),
  and not charged to the program's memory group.

### 1.3 Recovery

- **The timeout:** 2000 ms on every queue unless `lockup_timeout` says otherwise
  (`amdgpu_drv.c:355-366`).
- **At a timeout** (`amdgpu_job.c:88-197`), in this order:
  1. soft recovery, which kills the job's waves, where the ring supports it (`:114-120`);
  2. a reset of the one queue (`:132-152`);
  3. a soft reset of the IP block (`:154-163`);
  4. a full GPU reset, `amdgpu_device_gpu_recover` (`:165-185`).
- **Queue reset on this card:**
  - GFX and compute queues have it when the ME firmware is at least 2660 and the MEC
    firmware at least 2920 (`gfx_v12_0.c:1556-1569`). The files the card loads, read from
    the pinned copies whose SHA-256 the boot log printed, are ME 3110 and MEC 3490
    (`gc_12_0_0_me.bin`, `gc_12_0_0_mec.bin`, `ucode_version` at byte 16,
    `amdgpu_ucode.h:30-37`; `amdgpu_gfx.c:1529`, `:1590`).
  - SDMA 7 always has it (`sdma_v7_0.c:1338-1342`).
- **The guilty job** gets `-ETIME`, the rest of its context `-ECANCELED`, and other
  contexts' work is re-emitted (`amdgpu_fence.c:763-777`). New submissions to the guilty
  context fail with that error (`amdgpu_ctx.c:473-477`); queued ones are dropped
  (`amdgpu_job.c:408-410`). `CTX_OP_QUERY_STATE2` reports reset and guilty
  (`amdgpu_ctx.c:551-593`), which RADV turns into a lost device.

### 1.4 What RADV needs

- **Device creation:** a sync provider with `wait`, or RADV refuses the device
  (`ac_gpu_info.c:1513-1516`). Mesa's DRM provider offers timelines when
  `DRM_CAP_SYNCOBJ_TIMELINE` is set (`u_sync_provider.c:142`); the Vulkan runtime probes a
  signalled sync object with a zero-timeout wait (`vk_drm_syncobj.c:659-705`).
- **Sync files inside one program.** A submission with no command buffers but with waits
  (`radv_amdgpu_cs.c:1333-1334`) exports each wait as a sync file, merges them, and imports
  the result into the queue's sync object (`:1182-1265`). A failed export is
  `VK_ERROR_DEVICE_LOST`. Mesa merges with `SYNC_IOC_MERGE` and waits with `poll()`
  (`util/libsync.h:116`, `:132`, `:160`). So descriptors are needed by step D, and not only
  for sharing between programs.
- **Not needed:** the eventfd ioctl (Mesa never calls it) and user-mode queues (R1 §3.2).

### 1.5 When a program closes the node, or dies

`amdgpu_flush` waits, for at most `MAX_WAIT_SCHED_ENTITY_Q_EMPTY` (1 s,
`gpu_scheduler.h:36`), for each entity's queue to be handed to the ring
(`amdgpu_drv.c:3048-3058`). How it waits depends on the closing task
(`sched_entity.c:354-383`):
- **exiting** (`PF_EXITING`): it waits up to the timeout, then, if the process was
  killed, drops the queued jobs, whose fences end with `-ESRCH` (`sched_entity.c:278`);
- **otherwise:** it waits until the queue is empty, and a kill ends the wait.

Then `drm_sched_entity_fini` drops whatever is still queued (`sched_entity.c:397-404`).
Jobs already on the ring finish or time out. Buffers they use are freed only after their
fences signal.

## 2. RenkuOS's side

### 2.1 Descriptors

- **A descriptor's kind is its `fd_ops`.** `struct file_descriptor` has no type field, only
  `ops` and a `cookie` (`headers/private/kernel/fs/fd.h:23-67`). Sockets make theirs with
  `alloc_fd` and `new_fd` under the I/O context's lock, set close-on-exec and close-on-fork
  from the flags (`socket.cpp:406-427`), and recognise their own with
  `descriptor->ops != &sSocketFDOps` (`socket.cpp:368-380`).
- **Modules use the same calls.** The Unix socket module, a kernel add-on, takes
  descriptors with `get_open_fd` (`unix.cpp:334`) and installs them in the receiving team
  with `new_fd` (`unix.cpp:436`). It passes any kind (`SCM_RIGHTS`, `unix.cpp:315-345`).
- **Today the layer has none:** `get_unused_fd_flags` fails with `-EOPNOTSUPP`, `fget`
  returns `NULL` (`layer/src/linux/vfs.c:581-614`; M2 §3.4). So every descriptor path
  fails closed now.

### 2.2 A driver can be unloaded under a descriptor

devfs reloads a legacy driver whose binary changed once no device of it is open
(`legacy_drivers.cpp:785-789`, `:1293-1308`). A sync file isn't a devfs open. A program
that keeps one after closing its node would hold `fd_ops` and fences whose code was
unloaded. The design must stop the driver's code being reached after `uninit_driver`.

### 2.3 Which thread closes a dead team's files

The team's I/O context is put in `Team::~Team` (`team.cpp:519-526`), in whichever thread
drops the last reference to the team, which may be another team's thread. The layer never
sets `PF_EXITING` (`layer/include/linux/sched.h:128-129`). M1 §3.16.1 meant the flush to ask
about the file's team instead (`M1-amdgpu-bringup.md:1605-1608`), but that was never
built. So today a dead program's queue is drained in full, without Linux's one-second bound,
by a thread that may belong to someone else.

### 2.4 Limits on kernel objects

RenkuOS counts its own kernel objects: at most 4096 ports system-wide, refused with
`B_NO_MORE_PORTS` (`port.cpp:448`, `:1003-1007`); 4096 semaphores by default, at most
65536 (`sem.cpp:121-122`); 256 descriptors per team by default, at most 8192
(`vfs.h:27-28`); and 8 MiB of port messages per team (`port.cpp:442`).

### 2.5 Clocks

Sync object waits take an absolute `CLOCK_MONOTONIC` time from the program. RenkuOS's
`CLOCK_MONOTONIC` is `system_time()` (`clock_support.cpp:61-62`); the layer's `ktime_get`
is `system_time_nsecs()` (`layer/src/linux/clock.c:71-74`, `layer/src/renku/time.cpp:19-22`),
the same clock. Checked by reading, not yet run.

## 3. The design

### 3.1 Submission

- Unchanged Linux code: the CS, context, BO list, wait and fence ioctls, as amdgpu and DRM
  flag them. `AMDGPU_SCHED` stays master only, and high priority stays the master's (S3).
- The render node already forwards them (M3 §3.1). Nothing is added to the node for
  submission itself.

### 3.2 Sync objects

- `drm_syncobj.c` as compiled, on each DRM file. Both caps read 1.
- This settles ARCHITECTURE §5's open point "how the sync objects are reached": through
  each node's DRM file, as on Linux. Sync between drivers, and between programs, goes
  through sync files (§3.3), as it does on Linux.
- Decision 5 holds: `drm_syncobj.c` is MIT. The fence core under it is Linux's, as phase 1
  chose.

### 3.3 Descriptors for GPU objects (gpu module)

A RenkuOS/Source change to `generic/gpu` (still `v1`, unreleased, so it adds to the end of
the table, as `map_physical_runs` did):

- **A descriptor kind of the gpu module's own:** its `fd_ops` and a cookie, a
  `gpu_file` holding the driver's object, the driver's hooks and its owner (below).
  Recognised by its `fd_ops` and owner, as sockets are recognised (§2.1).
- **Linux's split, kept:**
  - `file_reserve(flags, &number)` installs a descriptor with no object yet in the calling
    team and returns its number. Until it is installed, every operation on it fails.
  - `file_install(number, owner, object)` gives it the object.
  - `file_unreserve(number)` closes it, but only if the team's slot still holds that
    descriptor. Another thread of the team may have closed it, or reused the number.
  - The layer's `get_unused_fd_flags`, `fd_install` and `put_unused_fd` sit on these, with
    `O_CLOEXEC` passed through.
- **Lookup:** `file_get(owner, number, &object)` takes a reference, only for a descriptor of
  that owner in the calling team, and `file_put` drops it. The layer's `fget` and `fdget`
  sit on these. Any other descriptor gives `NULL`, as on Linux.
- **The hooks:** ioctl, select and deselect, and release.
  - The layer's hooks call the file's own `f_op`: `unlocked_ioctl` after the same
    translation of RenkuOS's ioctl encoding as the node (M2 §3.5), and `poll` through the
    node's select bridge (`layer/src/linux/drmnode.c:182-202`). Release is `fput`.
  - Read, write, seek and stat fail. No file opened this way has them.
- **The owner and unloading** (§2.2):
  - The driver makes an owner at load, with `file_owner_create`.
  - In `uninit_driver`, `file_owner_detach` waits for hook calls in progress to return,
    then releases every live object of that owner.
  - Its descriptors stay in the teams that hold them, but they are dead: every operation
    fails, and freeing one calls nothing.
  - So no driver code runs after `uninit_driver`, and the fences are released while their
    code is still loaded.
- **Which files:**
  - The layer installs only sync files (`sync_file_fops`) and sync object files
    (`drm_syncobj.c`'s `fops`). It warns and refuses any other file.
  - PRIME stays closed (§3.5).
- **Limits:** each descriptor takes a slot in the team's descriptor table, RenkuOS's own
  limit (§2.4).
- **Inheritance and passing:** as any descriptor: inherited by `fork()` unless
  close-on-fork, closed by `exec()` with close-on-exec, and passed with `SCM_RIGHTS`. A team
  that receives a sync file may wait on it and import it into its own DRM file, as on Linux.

### 3.4 A dead program's queue

- The node's close hook asks the gpu module whether the client's team still exists, using
  M0's team ID and serial number. The new call is `client_team_alive`.
- If the team is gone, or is shutting down, the close runs with `PF_EXITING` and
  `exit_code = SIGKILL` set on the closing task, for the flush only.
  - So the flush waits at most a second.
  - Then the jobs still queued are dropped with `-ESRCH`, as for a killed process on Linux.
- A living team's close keeps Linux's wait, which a kill ends.
- This replaces M1 §3.16.1's plan, which was never built.

### 3.5 What stays closed

- **PRIME** (`DRM_IOCTL_PRIME_HANDLE_TO_FD`, `FD_TO_HANDLE`): refused by the node with
  `-EOPNOTSUPP` until Decision 8b. Sharing a buffer between programs brings its own threats,
  and they get their own note: memory held by another team, mappings of imported buffers,
  and the M3 pin limits.
- **The sync object eventfd:** `-ENOSYS`, as now (`layer/include/linux/eventfd.h:5-7`).
  RenkuOS has no eventfd.
- **User-mode queues, KFD:** as M3 §3.5.

### 3.6 Counts on kernel objects (a choice)

Linux allocates sync objects, contexts and buffer lists without limit (§1.2). On RenkuOS,
one program could fill the kernel heap with them. RenkuOS limits its own objects (§2.4), so
the node counts these:

- **Where the counts are kept:** for each client, and summed for each team over all its
  clients (as M3 §3.4 counts pins).
- **What is counted:** reserved before a create is forwarded (`SYNCOBJ_CREATE`, a
  `SYNCOBJ_FD_TO_HANDLE` that makes a handle, `CTX` alloc, `BO_LIST` create); given back if
  the create fails, on a successful destroy, and at close.
- **The limits:** 65536 sync objects per team, RenkuOS's largest semaphore table
  (`sem.cpp:121`), and 4096 contexts and 4096 buffer lists per team, its port and default
  semaphore counts (`port.cpp:448`, `sem.cpp:122`).
- **Past a limit:** `-ENOMEM` (`B_NO_MEMORY`), as a full handle table gives.

Not counted, as on Linux:
- **The points of a timeline,** which are freed as they signal.
- **A CS ioctl's chunk copies,** which are freed when the ioctl returns.

## 4. Threats and answers (R9 §6.3)

| R9 | Here |
|---|---|
| T1 | CS chunks, sync object arrays and timeouts copied by Linux's code over the layer's checked `copy_*_user`; `kvmalloc` refuses above `INT_MAX`. The descriptor hooks copy through the same translation as the node |
| T2 | Command buffers run in the file's own GPU address space; the kernel writes the page tables; illegal commands fault the ring (§1.1). Tested with a copy to an unmapped address |
| T6 | Sync objects are per-file handles. A descriptor is reached only through the calling team's own table (`file_get`), and only if it is a GPU file of that driver. Another team gets a sync file only if it is passed one, as on Linux |
| T7 | A descriptor holds a reference on its file; the owner's detach releases them all while the driver is loaded (§3.3); dead descriptors call nothing |
| T9 | High priority and `AMDGPU_SCHED` only for the master (S3) |
| T10 | 2 s timeout, queue reset, guilty context refused (§1.3); counts per team (§3.6); descriptors within the team's table |
| T11 | A dead team's queue: one second, then dropped (§3.4); jobs on the ring finish or are reset; buffers freed after their fences |
| T14 | Every refusal from DRM, amdgpu and the scheduler is returned; PRIME refused, never faked; the eventfd ioctl fails as on Linux without eventfd |
| S5 | Device descriptors work only in their team (M0); sync files and sync object descriptors may be passed, as S5 allows |

## 5. Tests

**Host, lighter:**
- The descriptors' bookkeeping in the gpu module's test:
  - reserve, install, unreserve after another close, and lookup by another owner;
  - detach while held.
- Each with a planted bug, since these are safety rules.
- The counts in `test_drmnode.c`: a create past the team's limit fails and nothing stays
  counted.

**On the card, the gate (ARCHITECTURE §10.2).** The probe is `check-submit`, in the libdrm
tree, after libdrm's own `amdgpu_stress.c` (MIT) for the SDMA copy. Three runs, each light
and short.

Copies and sync:
- A 4 MiB copy on GFX (CP DMA) and on SDMA (linear copy), checked word for word.
- A timeline sync object:
  - points signalled by those submissions and from the CPU;
  - waits for a point, for any and for all, with a timeout that expires;
  - a wait for submission before the point is submitted.
- Sync files:
  - exported, merged and imported back in one program;
  - one passed to a child over a socketpair, which waits on it with `poll()`.
- The eventfd and PRIME ioctls refused.

Bad command buffers, each followed by a good copy on a new context:
- a GFX wait that never ends (`WAIT_REG_MEM` on memory), reset at the timeout;
- an SDMA poll that never ends, likewise;
- an illegal GFX opcode, which faults the ring;
- an SDMA copy to an address the program never mapped, which must show as a VM fault, while
  a canary buffer stays unchanged.
- After each: the guilty context's next submission fails, and the query says guilty.

Death and refusals:
- A child with hanging jobs queued is killed. The parent then sees:
  - the child's memory back where it started, as in M3's gate;
  - the GPU free within the timeout plus a second.
- A sync file from another team is refused unless it was passed.
- Past each count, `ENOMEM`.

Temperatures are read before, between and after the phases. Every hang is a GPU waiting on
memory, at no load.

## 6. Not verified

- That the queue reset works on RenkuOS. It is read, not run. If it fails, amdgpu goes on
  to a full GPU reset:
  - that resets the display too, and runs paths no test has reached (PCI state restore,
    every IP block resumed);
  - the screen may go black, or the machine hang.
  - The card session says so before the bad-command-buffer phase, and starts with the
    machine otherwise idle.
- That the GFX IB tests at start ran and passed (inferred, §1.1).
- That `poll()` on a gpu module descriptor reaches `sync_file_poll` through the select
  bridge (read, not run).
- That RenkuOS's team removal happens before the I/O context is put, so `client_team_alive`
  is false by then. *Now read:* the team leaves the hash before it is marked dead
  (`team.cpp:3227-3235`), and its files are closed in `Team::~Team` (`team.cpp:519-526`),
  later. Not run.
- That a `select()` or `poll()` already waiting on a descriptor when the driver stops ends
  only at its timeout (`gpu_module.h`, `file_owner_detach`): by design, never seen.
- That the reset domain's single-threaded workqueue and the scheduler's ordered queues
  behave under the layer as Linux's do with a reset in progress (`workqueue.c` follows
  Linux's semantics, M1 §3.16.3; not run with a reset).
- How RADV behaves at a count limit (§3.6).

## 7. As built (2026-12-14)

Built on the build VM (hrev60072+2416), not yet run on the card. Each commit says how it was
tested.

- **The gpu module** (RenkuOS dev tree, 6012e8cf, 5fcf245a): descriptors of its own kind
  (`file_*`), `client_team_alive`, the module kept loaded; its test driver and probe test
  basics, reservations, select, teams (fork, close-on-fork, `SCM_RIGHTS`, a killed child)
  and detach.
- **The layer's descriptors** (driver tree, 965cda3): `fd.c` and `files.cpp`, as §3.3 says.
  - `fd_install` gives a program only a file made as a sync file or a syncobj file on the
    anonymous mount (`vfs.c`, `renku_file_installable`); any other is refused with a warning.
  - The driver detaches the owner before it unbinds the card, then runs the puts that wait.
  - `ETIME` and `ENODATA` added to the error map: RADV tells a guilty submission by them
    (`radv_amdgpu_cs.c:1879-1887`), and they reached programs as a bare `B_ERROR`.
  - Host test `test_fd` (199 checks) and nine planted bugs, all caught.
- **The node** (driver tree, c93d16c):
  - §3.4's flush, with a host check and two planted bugs.
  - §3.5's PRIME refusal.
  - §3.6's counts, with two changes from the plan, below.
- **The probe** `check-submit` (libdrm tree, 52c05f0), as §5 says. The light parts run by
  default; the bad jobs only with `--hangs`, and the kill only with `--kill`.

**Changes from §3.6 and §5, found while building:**

- *A count can't trust the op it reads.* The ops of `CTX`, `BO_LIST`, `SYNCOBJ_FD_TO_HANDLE`
  and `FENCE_TO_HANDLE` are in the program's memory, and `drm_ioctl` copies them after the
  node could read them (`drm_ioctl.c:834-932`). So a program could pass the node "query" and
  `drm_ioctl` "alloc". Instead:
  - the node tells the commands apart by number alone, as `drm_ioctl` dispatches them;
  - a command reserves what it can add, before it runs;
  - after it runs, `SYNCOBJ_CREATE` and `DESTROY` settle by one, and the others by counting
    the client's own table (`syncobj_xa`, `ctx_handles`, `bo_list_handles`);
  - a per-client lock keeps these commands of one client from running together, so the
    counts and the tables agree. None of them waits on the GPU.
  - *Replaced for `CTX` and `BO_LIST` after the card session (§8):* reserving by number
    refused their frees at the limit.
- *Buffer lists are also counted by their entries.* A list may name one buffer many times
  (`amdgpu_bo_list.c:60-110` doesn't check), up to 128K entries (`:39`, `:169`). So 4096 lists
  could hold half a billion entries. A team's lists together may hold as many entries as
  Linux allows in one list. A command is let in while the team is under that, so a team
  holds at most twice it. (Exact since §8: a list holds what its copied argument asks.) Neither RADV nor radeonsi uses the buffer-list ioctl; both pass
  buffers in the CS (`radv_amdgpu_cs.c:1849-1857`, `amdgpu_cs.cpp:1323`).
- *Where the counts are tested.* They are RenkuOS-side code (`driver/node.cpp`), so the host
  can't run them. The card probe fills each one to its limit and back, in a child process.
- *Not done in the probe:* an illegal GFX opcode. No pinned source names an opcode that the
  CP rejects.
- *Descriptors a program holds are counted only by RenkuOS's table.* A sync object exported
  as a descriptor, with its handle destroyed, stays alive without a count. That is bounded by
  the team's descriptor limit (256 by default, at most 8192, `vfs.h:27-28`).

## 8. On the card (2026-12-14)

An RX 9060 XT (1002:7590), RenkuOS hrev60072+2416. The person was at the machine and saw the
screen. Outputs are kept with the binaries (`captures/2026-12-14-m4/`, not tracked).

- **Install:** `install-driver.sh hold`, reboot, `update` (the gpu module, driver,
  accelerant and libdrm, every checksum as built), reboot. The desktop came up through
  amdgpu (the person saw it); the boot log had only the known `optc401_disable_crtc`
  REG_WAIT warning.
- **The gpu module probe:** 113 of 114, then 114 of 114. The one failure was the probe's:
  `fd_ioctl` turns a hook's `B_DEV_INVALID_IOCTL` into `ENOTTY` for every descriptor
  (`fd.cpp:557-561`). Fixed in the probe (RenkuOS dev tree 1d5856f7).
- **`check-submit`, light parts:** three runs.
  - Run 1, 38 checks, 9 failed. The probe's SDMA copy had CPV set and 7 dwords; SDMA 7's
    is 8 (`sdma_v7_0.c:1766-1783`, `copy_num_dw` `:1812`). The engine ran the first packet
    and stopped; after 2 s amdgpu reset that queue alone ("Ring sdma0 reset succeeded").
    That context was then guilty, which failed the sync file part. Two more of the probe's
    own mistakes: a wait for any over a sync object without a fence needs
    `WAIT_FOR_SUBMIT` (`drm_syncobj.c:1080-1091`); and in a `fork()` child, libdrm_amdgpu's
    deduplicated device was the parent's, on the parent's descriptor, which the node
    refused to the child's team, as R9 S5 says (fixed with `amdgpu_device_initialize2`).
  - Run 2, 40 checks, 2 failed: a job held by a sync object point the CPU signals later,
    which amdgpu can't do (`amdgpu_cs.c:471-480`: no fence yet is `EINVAL`, and
    `WAIT_FOR_SUBMIT` blocks the submission itself, `drm_syncobj.c:420-442`); the probe now
    holds the job with a GFX wait on a word the CPU writes. And the counts, below.
  - Run 3, 44 checks, 1 failed: the counts. Probe fixes: libdrm tree 2ad2139, b4cf399.
  - Passing: GFX CP DMA and SDMA copies of 4 MiB (GTT to GTT, GTT to VRAM); timeline points
    from submissions and from the CPU; waits for a point, for submission, for any and for
    all, and timeouts; sync files exported, merged, polled, imported, from
    `FENCE_TO_HANDLE`, and passed to a child over `SCM_RIGHTS`, which polled it unreadable
    and was woken; a device descriptor refused as a sync file; PRIME and the eventfd
    refused; sync objects held at 65536 per team, given back at destroy and at close;
    contexts and buffer lists held at 4096.
  - The GPU's edge temperature stayed between 35 and 37 C, memory at 56 C.
- **The counts' bug:** a team at its context or buffer-list limit could free none of them.
  `CTX` and `BO_LIST` reserved by number, so a free was held as a create, and refused. It
  failed closed: nothing went past a limit, and a close gave everything back.
- **`--hangs`, once:** a GFX wait that never ends, an SDMA poll that never ends, an SDMA
  copy to an unmapped address. The two waits: each fence signalled after about 2030 ms,
  amdgpu reset that ring alone ("Ring gfx_0.0.0 reset succeeded", "Ring sdma1 reset
  succeeded", "no recovery needed"), the context was guilty (`QUERY_STATE2` flags 0x5) and
  its next submission refused with `ETIME`, and a new context's copy was right. The copy:
  a page fault logged (`[gfxhub] page fault`, SDMA1, `PERMISSION_FAULTS`), the write
  dropped, the canary beside it unchanged, the fence signalled at once. No full GPU reset.
- **`--kill`, once:** a child queued a stalled GFX job and four behind it and was killed;
  its ring was reset at the timeout, this program's copy finished 1028 ms after the kill,
  and the child's memory came back.
- **After both,** the person saw the screen as normal.

**The fix for the counts (driver tree, after the session):** for `CTX` and `BO_LIST` the
node copies the argument (`user_memcpy`, the exact size of amdgpu's command), the
reservation is read from that copy (`node_commands.c`: `ALLOC_CTX` one context, `CREATE`
one list and its `bo_number` entries, `UPDATE` its entries, anything else nothing), and
Linux runs on the same copy: `drm_ioctl`'s lookup in amdgpu's table and `drm_ioctl_kernel`,
inside `amdgpu_drm_ioctl`'s runtime PM hold, as Linux's 32-bit calls do
(`drm_ioc32.c:112-319`). Another size or direction of those two commands is refused
(`EINVAL`); `drm_ioctl` would have zero-filled it. A team's limit now refuses only a
command that would pass it, so a free is never refused. Host test `test_commands` (23
checks) and three planted bugs, all caught.

**The fix on the card (2026-12-14, later the same day):** driver tree 965d888, installed by
hold/update with the same gpu module, accelerant and libdrm. The boot was as before (DCN
4.0.1, three sensors, 39 modes, only the known `optc401` REG_WAIT warning). One light
`check-submit` run: 44 checks, 0 failed. The counts child made 4096 contexts and 4096
buffer lists, and freed every one (none refused); a list of 131072 entries was taken, and
another then refused; sync objects stopped at 65536. Temperature after the run 35.0 C. The
module probe, run once with `gpu_m0test` loaded for it and removed after: 114 passed,
0 failed. The syslog shows only the probe's own refused firmware cases and the clients
freed. Run by the agent over ssh. app_server's log shows the accelerant on amdgpu; the
person reported the reboot, not yet what the screen showed.

