# M1. amdgpu on the RX 9060 XT: the compatibility layer and bring-up

**What M1 builds** ([ARCHITECTURE.md](../ARCHITECTURE.md) §10.2, Decision 1, K1):

- the compatibility layer: the Linux kernel functions and headers that amdgpu, the DRM core,
  TTM and the GPU scheduler use, written for RenkuOS's kernel;
- Linux's amdgpu, with its display code, built on that layer as one RenkuOS kernel add-on;
- a test driver that starts it on the RX 9060 XT (1002:7590) when a test asks, and stops it.

**The gate:** the syslog shows soc24, GMC 12, IH 7, PSP 14, SMU 14, display, GFX 12, SDMA 7
and MES 12 started, each with the version of its firmware file, and the machine reboots
cleanly. Three times.

M1 also settles two probes by reading, to be confirmed on the card:

- **P3**, where the fence code comes from (§3.3);
- **P5**, what the screen shows while amdgpu takes over (§6.3).

**Status: design, first version, 2026-12-04.** Nothing is built or run. Every fact is cited;
what is a choice of this design is said to be one. Sections marked *to design in part 1* are
worked out, with their own citations, before their code is written.

Sources, as pinned in [SOURCES.md](../SOURCES.md):

- `linux-7.3`: amdgpu, DRM, TTM, the scheduler and the display code that are ported;
- `openbsd-src`: its Linux compatibility code, a source for the layer;
- `renkuos-source` at `c661e7e8` (hrev60072+2416; moved from `ba6f37a4` on 2026-12-12, M0 §11);
- `linux-firmware-20261124`.

## 0. In short

- **Linux 7.3's files are ported unchanged** where possible. The set is P1's build (R3 §8):
  amdgpu with its display code, `drm`, `drm_kms_helper`, `drm_display_helper`, `ttm`,
  `gpu-sched`, and the small helpers. Changes that can't be avoided are a patch series,
  each patch with its reason.
- **The layer replaces Linux's own headers** (`include/linux`, `include/asm`, and the rest
  P1 listed), and implements the functions behind them on RenkuOS's kernel. It is written
  for this project. OpenBSD's public-domain and ISC headers and `drm_linux.c` are used as
  a starting point where they fit, with their notices kept.
- **One kernel add-on,** loaded as a legacy driver. It does nothing when loaded. A test
  program starts amdgpu through a control node, and chooses which blocks start (§4).
- **No node for programs in M1.** DRM's device nodes are not published until M2 and M3.
- **System memory is always cached.** RenkuOS refuses any other memory type over RAM.
  amdgpu has a configuration for that already: built without `CONFIG_X86_PAT`, it never asks
  for write-combined system memory (§3.4).
- **Firmware comes from the pinned linux-firmware,** through M0's `request_firmware`
  (§5).
- **Bring-up is staged:** a few blocks at a time, with amdgpu's own `ip_block_mask`, and a
  reboot after each run (§6).
- **The card's power management stays at amdgpu's defaults.** Those are the settings Linux
  runs on this card every day on the other OS. Overclocking is off by default, and nothing
  in M1 changes clocks, voltages, power limits or fans (§6.2).
- **By reading, the screen goes black when the display block starts,** and stays black
  until a mode is set, which is M2 (§6.3). ssh stays the console.

## 1. Scope

**In M1:**

- the layer, enough for every Linux symbol the ported code links against (P1: about 735
  core-kernel symbols and 231 headers, R3 §8.3, §8.4);
- the build of the ported code as a RenkuOS kernel add-on (§7);
- amdgpu's start on the card, as far as the gate, and its removal;
- the test driver, its control node, and the test program.

**Not in M1:**

- device nodes for programs, and every DRM and amdgpu ioctl. They come with M2 (display) and
  M3 (buffers);
- user pointers (HMM, `CONFIG_DRM_AMDGPU_USERPTR`), paging buffers out (shmem, shrinkers):
  designed at M3. They are the services R3 §8.6 lists as needing RenkuOS kernel support;
- video decode and encode (VCN, JPEG): masked off (§6.1);
- suspend, resume, runtime power management and GPU reset;
- KFD, the compute interface RADV doesn't use (off in P1's build, R3 §8.1).

## 2. What is ported

**From `linux-7.3`, unchanged where possible:**

- `drivers/gpu/drm/amd` (amdgpu, its display code, `pm`, `include`);
- the DRM core, `drm_kms_helper` and `drm_display_helper` (`drivers/gpu/drm/*.c`,
  `drivers/gpu/drm/display`);
- `drivers/gpu/drm/ttm`, `drivers/gpu/drm/scheduler`, and the small helpers P1 found loaded
  (R3 §8.2);
- `include/drm`, `include/uapi/drm`;
- Linux's MIT-licensed shared code: `drivers/dma-buf/dma-resv.c`, `drivers/gpu/buddy.c`,
  `drivers/video/aperture.c`, `drivers/video/hdmi.c` (R3 §8.5);
- `lib/refcount.c`, Linux's out-of-line reference-count functions, GPL-2.0 (§3.8);
- `lib/vsprintf.c` adapted, with `string_escape_mem` from `lib/string_helpers.c`,
  GPL-2.0-only (§3.10). `lib/ctype.c`, `lib/errname.c` and `lib/hexdump.c` unchanged,
  GPL-2.0 (§3.10, §3.11). `lib/ratelimit.c` and `kasprintf.c` follow unchanged when time
  and `kmalloc` are designed.
- `lib/hweight.c` unchanged, GPL-2.0, which Linux's x86 build doesn't build: it has its own
  assembly, called through an alternative (§3.11).

**Configuration** (a choice of this design, from P1's, R3 §8.1):

| Option | M1 | Why |
|---|---|---|
| `DRM_AMD_DC`, `DRM_AMD_DC_FP` | on | display is in the goal (ARCHITECTURE.md §1) |
| `CONFIG_X86_PAT` | off | system memory stays cached (§3.4) |
| `DRM_AMDGPU_USERPTR` | off | designed at M3 |
| `HSA_AMD` (KFD), SI, CIK, ACP, ISP | off | as in P1 |
| CEC (`CEC_CORE`, `CEC_NOTIFIER`) | on, and can't be off | the display code selects both (`drivers/gpu/drm/amd/display/Kconfig:11-12`). amdgpu itself calls only the notifier (`cec_notifier_conn_register`, `_unregister`, `cec_notifier_set_phys_addr`, `cec_fill_conn_info_from_drm`; P1's undefined symbols) and registers no CEC adapter, so no CEC device exists. The `cec` module is ported as Linux builds it. *Corrected:* the first version turned off `DRM_DISPLAY_DP_AUX_CEC`, which P1's build never had on |
| `DEBUG_FS` | off | no debugfs on RenkuOS. Linux's own stubs then return `-ENODEV` (`include/linux/debugfs.h`), and the DRM debugfs objects aren't built. Block tracing (`BLK_DEV_IO_TRACE`) selects it (`kernel/trace/Kconfig:736`), so that is off too; it isn't part of the port |

What each option turns off is checked when the build is set up in part 1. Where turning an
option off changes behaviour amdgpu needs, the option stays on and the layer provides it.

**Version.** The 7.3 sources are the pin, and every citation here is to them. The firmware
files are the pinned linux-firmware, which is newer than what the other OS on the test
machine loads (R3 §1.4, §5 below).

## 3. The layer

### 3.1 What it is made of

- **Headers** under the names Linux code includes (`<linux/…>`, `<asm/…>`, `<acpi/…>`).
  The ported code is compiled against these, never against Linux's own `include/linux`.
  - **Written for this project,** MIT.
  - **OpenBSD's headers as a start, where they fit.** Of the 288 in
    `openbsd-src/sys/dev/pci/drm/include/linux` and `include/asm`:
    - 201 say "Public domain";
    - 24 carry an ISC notice;
    - 5 an MIT notice;
    - 58 have no notice. Some are empty (`include/linux/anon_inodes.h`, 0 lines); others,
      such as `linux/bits.h`, are copied from Linux or i915 and say so (`linux/bits.h:1-4`,
      MIT). A file without a notice is not used until its origin is read.

    Many of them map Linux types onto OpenBSD's (for example a mutex onto an rwlock), so
    they are rewritten for RenkuOS. What is reused keeps its notice and authors
    (AGENTS.md §3).
- **Implementations,** in C, on RenkuOS's kernel API. OpenBSD's `drm_linux.c`, ISC
  (`openbsd-src/sys/dev/pci/drm/drm_linux.c:1-16`), already carries much of what is needed in
  OS-independent form. It has idr (`:808` on), xarray (`:1046` on), kthreads and kthread
  workers (`:272-430`) and the dma_fence family (`:1810` on). Its calls into OpenBSD's kernel
  are replaced with RenkuOS's.
- **Not used:** FreeBSD's LinuxKPI (read for facts only, R3 §3), and Linux's GPL-2.0-only
  files: `dma-fence.c`, `dma-buf.c`, `sync_file.c`, `dma-fence-chain.c`,
  `dma-fence-unwrap.c` (R3 §8.5). RenkuOS's licence rule (D3, R4 §10) would allow them in a
  package of their own. But the fence code is shared with `generic/gpu`'s sync objects at M4,
  which go into RenkuOS/Source under MIT (Decision 5).

### 3.2 Rules for the layer

These keep AGENTS.md §9's rule that imported checks are kept.

- **A function that checks, validates, allocates, maps or reports hardware state is
  implemented or fails.** It never reports success without doing its work. It fails with
  the error code Linux would return in the same situation.
- **A stub may succeed only for a registration whose absence only hides something:** sysfs
  attributes, hwmon, debugfs, tracepoints, perf counters. Each such stub is listed in the
  source and in this note's part 1 section, and logs once that it did nothing.
- **Privilege checks answer as S1 decided:** `capable()` is false for every program
  (ARCHITECTURE.md §12).
- **Every value a later milestone takes from a program is checked by amdgpu's own code,**
  which is unchanged. The layer's `copy_from_user`, `copy_to_user` and `access_ok` follow
  RenkuOS's rule for user data (R9 §4.3). They are not used in M1, which offers no ioctl.

### 3.3 The services, and where they come from on RenkuOS

| Linux service | On RenkuOS | Source |
|---|---|---|
| spinlocks, `spin_lock_irqsave` | `spinlock` with interrupts disabled | R4 §5 |
| mutexes, `ww_mutex` | `mutex`; `ww_mutex` the layer's own, from Linux's rules | §3.7 |
| rw semaphores, `rwlock_t`, seqlocks | Linux's `rwsem.c` on the layer's waits (RenkuOS's `rw_lock` has no trylock); `rw_spinlock`; Linux's `seqlock.h` | §3.16.5 |
| wait queues, completions, `schedule_timeout`, signals | Linux's `wait.c`, `swait.c` and `completion.c`; a `ConditionVariable` per task; RenkuOS's signal check | §3.16.2 |
| `preempt_disable` | the thread's `preemption_disabled`, as NVMM uses it | §3.16.2 |
| `jiffies`, ktime, delays, sleeps | `system_time_nsecs()`, `snooze`; `jiffies` computed when read | §3.15 |
| timers, hrtimers | one layer thread at `B_REAL_TIME_PRIORITY`, waiting with absolute timeouts; callbacks with preemption disabled (and interrupts, for irq-safe and hard ones), not `add_timer`'s interrupt-context hooks | §3.15; §3.16.3 |
| workqueues, delayed work, kthreads | kthreads on `spawn_kernel_thread`, joined with `wait_for_thread`; Linux's kthread worker; the layer's own workqueues after `workqueue.c`, all as unbound queues | §3.16.3 |
| `current`, pids, the program | a task per thread made at the layer's entry points; one leader per team, gone on the "teams" service's `TEAM_REMOVED` | §3.16.1 |
| interrupts | one MSI vector (`configure_msi`, `install_io_interrupt_handler`) | R4 §1, §5; R3 §2.4 |
| PCI config space, BARs, bus mastering | the PCI module | R4 §1 |
| `ioremap`, `ioremap_wc` | `map_physical_memory`, uncached or write-combining | R4 §2 |
| `kmalloc`, `vmalloc` | `malloc_etc`, areas | *to design in part 1* |
| pages, `alloc_pages`, `dma_alloc_coherent` | contiguous kernel areas, write-back | §3.4, §3.14 |
| DMA mapping | the physical address, checked against the device's DMA mask (S4) | §3.4, §3.14 |
| `request_firmware` | `generic/gpu`'s `request_firmware` | M0 §3; §5 |
| `kernel_fpu_begin`/`end` | `generic/gpu`'s `fpu_begin`/`fpu_end` | M0 §7, P4 |
| ACPI tables and methods (VBIOS from VFCT, ATIF, ATCS) | the ACPI module, `get_table` and `evaluate_method` | `renkuos-source/headers/os/drivers/ACPI.h:294`, `:269` |
| RCU, SRCU | the layer's own grace periods, from per-CPU counts of its atomic sections; SRCU on `srcutree.c`'s algorithm | §3.16.4 |
| atomics, barriers, `refcount_t`, `kref` | Linux's own x86-64 headers and `lib/refcount.c`, unchanged; the layer's `alternative.h` and `barrier.h` | §3.8 |
| `WARN`, `BUG`, `panic` | Linux's generic `bug.h`; a `panic` that never returns | §3.9 |
| `printk`, `pr_*`, `dev_*`, `snprintf`, `sscanf` | Linux's `lib/vsprintf.c`, adapted; out through `dprintf("%s")` | §3.10 |
| dma_fence | Linux's `drivers/dma-buf`, taken unchanged into the add-on (GPL-2.0 as a whole); changed from OpenBSD's ISC code (P3) on 2026-12-12 for Linux's exact semantics. `irq_work` runs in a worker (§3.18.4, step 3). Decision 5's MIT/ISC rule still holds for `generic/gpu`'s cross-driver sync objects (M4) | plan, phase 1 step 2 |
| `aperture_remove_conflicting_pci_devices` | Linux's, with nothing to detach; the boot framebuffer's VRAM kept reserved (§3.18.4, step 2) | R8 §8 |
| sysfs, debugfs, tracepoints, perf | stubs that hide (§3.2) | |
| hwmon | the device registered as Linux does, its sysfs groups unread; temperatures through the driver's own node (plan, phase 4) | §3.18.4, step 3 |

**P3, by reading:** OpenBSD carries amdgpu's `dma_fence` use with its own ISC code in
`drm_linux.c`: get, put, signal, wait, callbacks, arrays and chains (`:1810` to past
`:2491`). So Decision 5's "from MIT and ISC sources" has a source. It isn't yet checked
against Linux 7.3's `dma-fence.c` call by call; that is part 1.

### 3.4 Memory

- **System memory is write-back only.** RenkuOS's x86 kernel uses PAT when the CPU has it
  (`renkuos-source/src/system/kernel/arch/x86/arch_cpu.cpp:273-280`, `:335-343`). With PAT,
  a mapping of another type over a range of RAM is refused with `B_BUSY`, and a `KDEBUG`
  kernel panics (`arch_vm.cpp:576-597`; M0 §6.5).
- **amdgpu already has a configuration for this.** Without `CONFIG_X86_PAT`,
  `amdgpu_bo_support_uswc` returns false (`linux-7.3/drivers/gpu/drm/amd/amdgpu/amdgpu_object.c:593-607`).
  amdgpu then never asks for write-combined system memory. Its system-memory buffers are
  then cached, and the GPU snoops them. The layer leaves `CONFIG_X86_PAT` undefined, and
  `set_memory_wc` and its relatives fail rather than pretend.
  - The cost is speed, not correctness: Linux prints a warning saying so
    (`amdgpu_object.c:600-606`). Write-combined system memory needs RenkuOS kernel support
    first, and is a later proposal.
- **VRAM through the BAR is write-combining,** as the framebuffer driver already maps it.
  The card's BAR covers all 16 GiB (R3 §1.4; R4 §0).
- **No IOMMU** (R4 §2; S4). A DMA address is the physical address. The layer's `dma_map_*`
  functions check it against the mask amdgpu sets
  (`gmc_v12_0.c:918`, `dma_set_mask_and_coherent`), and fail if it is outside.
- **`struct page`, `vmap`, DMA mapping and scatter lists:** designed in §3.14. Folios and
  shmem come with paging out, at M3.

### 3.5 Floating point

- amdgpu's display code wraps its floating-point work in `kernel_fpu_begin` and
  `kernel_fpu_end` (`amd/display/amdgpu_dm/dc_fpu.c:102`, `:124`; R3 §8.3). The layer maps
  those onto `generic/gpu`'s `fpu_begin` and `fpu_end`. That pair was run under load in P4
  and M0 (M0 §7).
- **Only the files Linux builds with floating point are built with it.** Linux sets
  `CC_FLAGS_FPU` per directory, for example `display/dc/dml/Makefile:28` and
  `display/dc/dml2_0/Makefile:27`. The build copies Linux's per-file flags. Every other file
  is built with `-mgeneral-regs-only`, as the M0 module is.

### 3.6 Two sides, kept apart

- **RenkuOS's headers and Linux code can't meet in one file.** They use the same names for
  different things. RenkuOS defines `atomic_set(int32* value, int32 newValue)` and
  `atomic_add(int32* value, int32 addValue)`
  (`renkuos-source/headers/os/support/SupportDefs.h:262`, `:285`). Linux code calls
  `atomic_set` and `atomic_add` on an `atomic_t`, with its arguments the other way round.
- **So the layer has two sides** (a choice of this design):
  - **The Linux side:** headers under Linux's names. They define Linux's types, and the
    inline helpers that only touch data (lists, `kref`, atomics, barriers). They never
    include a RenkuOS header.
    - *Corrected:* the first version of this note had the atomics written on the
      compiler's `__atomic` builtins. They are Linux's own x86-64 headers instead (§3.8). Where a type holds a
    RenkuOS object, a mutex for example, it holds storage of a fixed size and alignment.
  - **The RenkuOS side:** C and C++ files that include RenkuOS's headers and no Linux header. They
    implement what touches the kernel: locks, waits, threads, timers, memory, PCI,
    interrupts, firmware. They are called through functions with C linkage.
  - **A bridge header** that includes neither side's headers. It gives each shared size and
    alignment as a constant. Each side checks them with `_Static_assert`, so a wrong size
    fails the build rather than corrupting memory.
- **Semantics follow Linux, and are read from Linux.** Where a Linux header is only a
  self-contained helper, it is taken unchanged and listed. Otherwise the layer's version is
  written against Linux 7.3's header, and its notes cite the lines it follows.
  For example, Linux's atomic operations that return a value are fully ordered, and those
  that don't are unordered (`linux-7.3/Documentation/atomic_t.txt:165-172`). Getting such a
  detail wrong does not fail loudly.
- **A name both sides use is a link between them,** with no compiler to check it. The add-on
  is linked against `kernel.so` (§7), so a Linux-side call to a function the add-on doesn't
  define binds to a RenkuOS kernel export of the same name, whatever it does. `panic` is
  one: Linux declares it never returning, and RenkuOS's returns (§3.9). So (a choice of
  this design, *to build in part 1*, with the link):
  - the build lists every undefined symbol of the Linux-side objects. Each must be
    defined in the add-on, by the layer's RenkuOS side, or be on a list of kernel exports
    checked to do what Linux's function of that name does (`memcpy`, `strlen`, ...), each
    with its citation. Any other symbol fails the build;
  - a name that must not bind to the kernel's function is renamed on the Linux side. The
    layer declares it first, with an assembler label, in a header the compiler reads
    before any other, and the Linux header's later declaration keeps that label. The
    Linux header itself stays unchanged.

### 3.7 Locking (part 1 design)

**RenkuOS's rules** (`renkuos-source` at `c661e7e8`):

- **A spinlock is held with interrupts disabled.** `acquire_spinlock` and
  `release_spinlock` panic on a `KDEBUG` kernel if interrupts are enabled
  (`src/system/kernel/smp.cpp:285-290`, `:335-340`); `try_acquire_spinlock` checks the same
  under `DEBUG_SPINLOCKS` (`:260-265`). A kernel without these checks doesn't look, but the
  rule is the same.
- **A mutex is never taken with interrupts disabled.** `_mutex_lock` panics if it is,
  outside kernel start-up (`src/system/kernel/locks/lock.cpp:1030-1031`).
- **A spinlock is valid when filled with zeros.** `B_SPINLOCK_INITIALIZER` is `{ 0 }`, or
  all zeros in the contention-debugging build (`headers/os/drivers/KernelExport.h:20-44`).
- **A zeroed mutex is not safe on a `KDEBUG` kernel.** `MUTEX_INITIALIZER` is
  `{ name, NULL, B_SPINLOCK_INITIALIZER, 0, 0 }` (`headers/private/kernel/lock.h:100-101`),
  so under `KDEBUG` its holder is 0. `_mutex_lock` takes a holder of 0 or -1 as free
  (`lock.cpp:1048-1049`). But `mutex_trylock` (`:1243-1250`) and
  `_mutex_lock_with_timeout` panic on a holder of 0, "using uninitialized lock". Only
  `mutex_init_etc` sets the holder to -1 (`:907-908`). So a mutex filled with zeros panics
  if a trylock comes first.
  - **The test kernel is a `KDEBUG` kernel.** The build's default is `KDEBUG_LEVEL` 2,
    which sets `KDEBUG` (`build/config_headers/kernel_debug_config.h:12-25`). Only arm64
    nightlies lower it (`build/jam/DefaultBuildProfiles:147-151`). The RX 9060 XT machine's
    kernel (hrev60072+1826) contains the `_mutex_trylock(): using uninitialized lock`
    message, read with `strings` on 2026-12-05. That message is only compiled under
    `KDEBUG`.
  - **To raise with RenkuOS:** the static initialiser and the debug trylock disagree. That
    is RenkuOS's to fix. The layer doesn't depend on a fix.
- **A mutex has the same size with and without `KDEBUG`:** an `int32` holder or count in
  the same place (`lock.h:21-30`). Its inline fast path differs, so the layer's RenkuOS
  side is built with the kernel's own debug configuration, as M0's module is.

**Linux's rules that differ:**

- `spin_lock()` leaves interrupts as they are; only the `_irq` and `_irqsave` forms
  disable them.
- Spinlocks may be released in a different order than they were taken.

**So, a choice of this design:**

- **Every spinlock disables interrupts on its CPU.** The layer counts the spinlocks held on
  each CPU. The first one disables interrupts and saves the previous state; the last one
  to be released restores it. Releasing out of order is then safe. The `_irqsave` forms
  return the state from before, as Linux's do, and their restore goes through the same
  count. Linux code never sleeps while holding a spinlock, so interrupts are off only as
  long as Linux would have preemption off.
- **A Linux `mutex` is a RenkuOS `mutex`,** in storage of fixed size inside the Linux
  structure. The bridge header fixes the size, and both sides check it.
  - `mutex_init` calls RenkuOS's `mutex_init`.
  - `DEFINE_MUTEX` and `__MUTEX_INITIALIZER` can't run code, so they fill the storage with
    the state `mutex_init_etc` leaves: zeros, except the holder (`KDEBUG`) or count field.
    That field's offset, and the value `mutex_init_etc` gives it (-1 under `KDEBUG`, 0
    without), come from the bridge header. The RenkuOS side checks both with
    `_Static_assert` against `offsetof(mutex, holder)` or `count`, and checks that the
    kernel's `KDEBUG` matches the one the Linux side was built for. The name stays `NULL`,
    as in `MUTEX_INITIALIZER(NULL)`.
  - `__mutex_init` takes Linux's three arguments (`linux-7.3/include/linux/mutex.h:60-76`),
    and ignores the lock class.
- **`ww_mutex`,** the mutex that DRM and TTM use to lock many objects without deadlock.
  Both of Linux's algorithms are used: `dma-resv`'s `reservation_ww_class` is wait-die
  (`DEFINE_WD_CLASS`, `drivers/dma-buf/dma-resv.c:57`), and the modeset locks'
  `crtc_ww_class` is wound-wait (`DEFINE_WW_CLASS`, `drivers/gpu/drm/drm_modeset_lock.c:81`).
  - **Not OpenBSD's.** Its version (BSD-2-Clause, Michael Neumann,
    `openbsd-src/sys/dev/pci/drm/include/linux/ww_mutex.h`) differs from Linux 7.3:
    - its two class macros are the same (`:61-71`), so wound-wait is never used;
    - `-EALREADY` is decided by the process (`:152`), not by the acquire context
      (Linux: `kernel/locking/mutex.c:628-630`);
    - a holder without a context makes every locker with one get `-EDEADLK` (`:175-198`).
      Linux returns `-EDEADLK` only to a context that already holds locks
      (`kernel/locking/ww_mutex.h:475-490`);
    - `ww_mutex_trylock` never records the context (`:115-119`), so
      `dma_resv_locking_ctx` (`include/linux/dma-resv.h:450-453`) would read `NULL`.

    So the layer writes its own, from Linux 7.3's rules. A wrong deadlock rule fails
    quietly, as a hang or as a buffer used under two owners.
  - **Linux's rules, which the layer follows:**
    - **The lock and the waiters.** `__mutex_lock_common` (`mutex.c:608-814`), with
      `__ww_mutex_add_waiter`, `__ww_mutex_check_kill`, `__ww_mutex_check_waiters`, `__ww_mutex_die`
      and `__ww_mutex_wound` (`kernel/locking/ww_mutex.h:311-623`).
    - **Ordering.** `__ww_ctx_less` compares stamps only (`:262-301`; the priority part is
      `PREEMPT_RT`'s).
    - **Trylock.** `ww_mutex_trylock` (`mutex.c:845-866`) never returns `-EALREADY`.
    - **The rest.** `ww_acquire_init`, `done` and `fini` follow `include/linux/ww_mutex.h:143-221`
      with `DEBUG_WW_MUTEXES` and `DEBUG_LOCK_ALLOC` off, as in Linux's own build
      (port-config.tsv). The debug-only fields are left out.
  - **Callers hold spinlocks.** TTM's LRU walk calls `dma_resv_trylock` and
    `dma_resv_unlock` with `lru_lock` held (`drivers/gpu/drm/ttm/ttm_bo_util.c:985-1008`).
    In the layer, a spinlock means interrupts are off, and a RenkuOS mutex can't be locked
    then. So:
    - **One layer spinlock guards all `ww_mutex` state:** each lock's context, each
      lock's waiter list, each context's counts. A wound reaches a context that may be
      waiting on another lock, which a per-lock spinlock would not cover. Linux expects
      little contention here (`Documentation/locking/ww-mutex-design.rst:360-362`).
    - **`base` is a RenkuOS mutex that is only ever trylocked and unlocked,** under that
      spinlock. Neither blocks, and both run with interrupts off: they take the mutex's
      own spinlock with `InterruptsSpinLocker` (`lock.cpp:1095-1133`, `:1239-1254`). So
      `mutex_is_locked(&ww->base)` stays true. On a `KDEBUG` kernel RenkuOS still panics
      on an unlock by a thread that isn't the holder (`:1099-1106`).
  - **Waiting** uses the layer's wait primitive (below). Each waiter has its own condition
    variable, so a wake reaches one thread, as Linux's `wake_q_add` does. The waiter arms
    it under the spinlock, drops the spinlock, then sleeps. Every state change happens
    under the spinlock, and a waker wakes only armed waiters. A waiter re-checks the lock
    and its kill condition each time it wakes, so no wake is lost.
  - **Who is woken, as in Linux:**
    - **On unlock:** the lock's first waiter (`mutex.c:1057`). A newcomer may take the lock
      first, as Linux's fast path allows.
    - **When a waiter joins:** younger wait-die waiters that hold locks, so that they back off.
    - **When a wound-wait holder is wounded:** the holder, if it is waiting on another
      `ww_mutex`. The context records the waiter it is sleeping in.
  - **Two layer fields Linux doesn't have:**
    - `struct ww_mutex` holds its waiter list, where Linux keeps it in the mutex;
    - `struct ww_acquire_ctx` holds the waiter it sleeps in.

    No imported code depends on either structure's size. `ww_mutex_init` is the only
    initialiser, as in Linux (`include/linux/ww_mutex.h:98-108`).
  - **`ctx->task`** is kept but set to `NULL`. Only `PREEMPT_RT`'s priority order reads it
    (`kernel/locking/ww_mutex.h:270-297`), and no imported file does.
  - **The `_interruptible` forms can be interrupted,** unlike the layer's
    `mutex_lock_interruptible`. A pending signal ends the wait with `-EINTR`, as in Linux:
    the waiter sleeps with `B_CAN_INTERRUPT`, which RenkuOS checks before blocking
    (`headers/private/kernel/thread.h:194-201`, `src/system/kernel/thread.cpp:3052-3059`).
- **The wait primitive,** for `ww_mutex` now and for wait queues and completions later. It
  is a RenkuOS `ConditionVariable` and a `ConditionVariableEntry`, in storage whose size
  the bridge header fixes.
  - `arm` builds the entry, and adds it with `ConditionVariable::Add`.
  - `sleep` runs `ConditionVariableEntry::Wait`, interruptible or not.
  - `wake` runs `NotifyAll`.

  This follows the same order as `ConditionVariable::Wait(mutex*)`
  (`src/system/kernel/condition_variable.cpp:305-313`), with the layer's spinlock in place
  of the mutex. `Wait` panics on a `KDEBUG` kernel if interrupts are off
  (`condition_variable.cpp:167-172`). So `sleep` is only called after the spinlock is
  dropped.

### 3.8 Atomics, barriers and reference counts (part 1 design)

**Linux's own x86-64 implementation, taken unchanged** (a choice of this design). Linux's
x86 atomics are inline assembly with a `lock` prefix and a `"memory"` clobber
(`linux-7.3/arch/x86/include/asm/atomic.h:31-36`). That is what amdgpu runs on under Linux
on this CPU. Writing them again on the compiler's builtins would mean mapping Linux's
memory model onto C11's, the kind of detail that doesn't fail loudly (§3.6).

- **Taken unchanged:**
  - `include/linux/atomic.h`;
  - `include/linux/atomic/atomic-arch-fallback.h`, `atomic-long.h` and
    `atomic-instrumented.h`, which Linux generates and commits;
  - `include/linux/instrumented.h` and `kmsan-checks.h`, empty with the sanitisers off;
  - `arch/x86/include/asm/atomic.h`, `atomic64_64.h`, `cmpxchg.h`, `cmpxchg_64.h` and
    `rmwcc.h`;
  - `include/asm-generic/barrier.h`.
- **Not taken: Linux's alternatives,** instructions that Linux patches for the CPU it runs
  on.
  - `ALTERNATIVE` puts the old instruction inline. It puts the replacement in
    `.altinstr_replacement`, and a record in `.altinstructions` for Linux to patch with
    (`arch/x86/include/asm/alternative.h:140-166`).
  - RenkuOS's kernel doesn't patch: neither `.altinstructions` nor `.smp_locks` appears
    under `src/system/kernel` (searched 2026-12-05). An unpatched alternative runs the old
    instruction, silently.
  - For `barrier_nospec`, `alternative("", "lfence", X86_FEATURE_LFENCE_RDTSC)`
    (`asm/barrier.h:48`), the old instruction is nothing. The Spectre v1 barrier would
    vanish.
- **So the layer has its own `asm/alternative.h`:** `LOCK_PREFIX` only, as `"lock "`. That
  is what Linux 7.3 gives with `CONFIG_SMP`, with no patching (`alternative.h:23-27`).
  - It defines no `ALTERNATIVE` macro. Code that uses one fails to build, and is
    looked at.
- **And its own `asm/barrier.h`, written from x86's 64-bit lines:**
  - `mb`, `rmb`, `wmb` are `mfence`, `lfence`, `sfence` (`asm/barrier.h:21-24`).
  - `smp_mb` is a locked add to the stack (`:53`). `smp_rmb`, `smp_wmb`, `dma_rmb` and
    `dma_wmb` are compiler barriers (`:50-56`). `smp_store_mb` is an `xchg` (`:57`).
  - Store-release and load-acquire are a compiler barrier and `WRITE_ONCE` or `READ_ONCE`
    (`:59-72`). The barriers around atomics are empty, since locked instructions already
    order (`:74-76`).
  - `array_index_mask_nospec` is x86's own `cmp` and `sbb` (`:36-45`).
  - `barrier_nospec` is `lfence`, always. Linux uses `lfence` when the CPU has
    `X86_FEATURE_LFENCE_RDTSC`, and the empty old instruction when it doesn't
    (`alternative.h:183-195`). Always is at least as strong.
    - It must be defined. `nospec.h` makes it empty otherwise (`include/linux/nospec.h:14-16`).
  - The rest comes from `asm-generic/barrier.h`, as on Linux (`asm/barrier.h:81`).
- **`CONFIG_SMP` is on.**
  - Without it, `asm-generic/barrier.h` makes `smp_mb`, `smp_rmb` and `smp_wmb` compiler
    barriers only (`:110-124`). On x86 the full barrier is the one that needs an
    instruction (`asm/barrier.h:53-56`).
  - Linux's own `LOCK_PREFIX` would be empty without it too (`alternative.h:25-27`).
  - No copied file tested `CONFIG_SMP` before, so `port-config.tsv` had no row for it. It
    has one now.
- **`CONFIG_JUMP_LABEL` is off,** for the same reason as alternatives: a static key patches
  code at run time (`arch/x86/include/asm/jump_label.h`). Off, a static key is an atomic
  count tested on each use, Linux's own fallback (`include/linux/jump_label.h:241-335`).

**Reference counts.** A `refcount_t` saturates instead of wrapping. An overflow, or a
decrement below zero, sets it to `REFCOUNT_SATURATED` and warns. A counting bug then leaks
the object rather than freeing it while it is in use (`include/linux/refcount.h:8-41`,
`:113-125`). That is a security check of the imported code (AGENTS.md §9), so it is kept
exactly.

- **Taken unchanged:**
  - `include/linux/refcount.h`, `refcount_types.h`, `kref.h` and `limits.h`;
  - `lib/refcount.c`, built as a fifth object that Linux builds into its kernel (§2). It
    holds `refcount_warn_saturate`, which stores the saturated value (`lib/refcount.c:13-15`).
    It also holds the `dec_and_lock` forms that `kref_put_mutex` and `kref_put_lock` call
    (`include/linux/kref.h:86`, `:108`). It is GPL-2.0 (`:1`), as the add-on as a whole is.
- **Linux's saturation argument holds on RenkuOS:**
  - It counts on there being at most `PID_MAX_LIMIT` tasks, 0x400000, to keep a saturated
    count from leaving the saturated range (`refcount.h:42-51`). RenkuOS allows 4096
    threads (`src/system/kernel/thread.cpp:85`, checked at `:1154`, and never raised).
  - It also counts on an attacker not being able to repeat kernel oopses in the middle of
    a refcount operation. On RenkuOS a `BUG` stops the machine (§3.9).

**Linux's always-on errors are kept.** Linux makes some warnings errors for every file it
builds (`scripts/Makefile.warn:13-16`, `:97-103`), and they are in P1's command lines:

- `implicit-function-declaration`;
- `implicit-int`;
- `return-type`;
- `strict-prototypes`;
- `date-time`;
- `incompatible-pointer-types`;
- `designated-init`.

§7's sort left them out. They are kept now, for the Linux files and the layer's. While the
layer is incomplete, a call to a function it doesn't declare yet would otherwise compile as
returning `int`, and a returned pointer would lose its upper half.

### 3.9 `WARN`, `BUG` and `panic` (part 1 design)

- **Linux's x86 `WARN` and `BUG` execute `ud2`** (`arch/x86/include/asm/bug.h:113-119`,
  `:130-136`). Linux's trap handler finds the location in a table (`include/linux/bug.h:44`).
  - A `WARN` returns its condition, and the code goes on (`asm-generic/bug.h:153-160`).
  - On RenkuOS, `ud2` in kernel mode panics. #UD goes to `x86_unexpected_exception`
    (`src/system/kernel/arch/x86/64/descriptors.cpp:499`), which panics for a kernel
    frame (`arch/x86/arch_int.cpp:226-231`). So every `WARN` would stop the machine.
- **So the layer's `asm/bug.h` defines neither `HAVE_ARCH_BUG` nor `__WARN_FLAGS`,** and
  includes Linux's generic `asm-generic/bug.h` unchanged. `CONFIG_GENERIC_BUG` is off.
  - `WARN` then calls `warn_slowpath_fmt` with the file, line and message
    (`asm-generic/bug.h:139-149`). The layer's version prints them and the caller's
    address, and returns.
  - `WARN_ONCE` keeps its own once flag (`:178-189`).
  - `BUG` prints and calls `panic("BUG!")` (`:72-77`).
- **`CHECK_DATA_CORRUPTION` keeps Linux's build's choice,** `BUG_ON_DATA_CORRUPTION` off:
  it warns, and the caller stops using the structure (`include/linux/bug.h:93-108`).
- **`panic` never returns, as Linux declares** (`include/linux/panic.h:13`, `__noreturn`).
  - RenkuOS's `panic` is declared without it (`headers/os/drivers/KernelExport.h:214`). It
    enters the kernel debugger, and returns when the person types `continue`
    (`src/system/kernel/debug/debug.cpp:2179-2192`, `:791`). Code compiled against Linux's
    declaration may have nothing after the call, so it would run on into whatever
    follows.
  - So the Linux side's `panic` is renamed to the layer's (§3.6). The layer formats the
    message and calls RenkuOS's `panic` in a loop that never ends. `continue` in the
    debugger then comes straight back to it.
- **Where the messages go is `printk`'s design,** §3.10. `printk.h` is taken unchanged.

### 3.10 `printk` and string formatting (part 1 design)

**What the code asks for.** The imported sources use these, counted in the compiled `.c`
files and every header under `linux/` of the dev tree, from string literals, comments
removed:
- `%p` extensions (Linux's `lib/vsprintf.c:2533-2627`):
  - `%pe` 37;
  - `%ph` 33, with `%phC`, `%phD`, `%phN` once each;
  - `%pV` 17;
  - `%p4cc` 13;
  - `%ps` 13;
  - `%ptSp` 3, `%pOF` 3;
  - `%pE` 2;
  - `%pad`, `%pap`, `%pGg` and `%pOFf` once each.
- Plain `%p`: 230.
- Length modifiers past C89: `%hhu` 12, `%Lx`/`%Ld`/`%Lu` 16, and `%z`.
- Other formatting functions, as words in the compiled `.c` files: `sprintf` 91, `snprintf` 71, `scnprintf` 13, `kasprintf` 11,
  `sscanf` 16, `print_hex_dump` 8, `__ratelimit` 8, and the `dev_*_ratelimited` macros.
- `%f`: about 3,100, all in the display code's DML. They are compiled out:
  - `dml_print` is `pr_debug` (`display/include/logger_types.h:51`), which is `no_printk`
    without `DEBUG`;
  - DML 2.1's double formats exist only above the default log level, `WARN`
    (`dml2_0/dml21/src/inc/dml2_debug.h:96`, `:168-180`).

  Linux's formatter has no `%f` either.

**RenkuOS's kernel `vsnprintf` is not a Linux formatter** (`src/system/kernel/lib/kernel_vsprintf.cpp`):
- `%p` prints the raw address, and the letters after it print as text (`:403-412`).
  `%pe`, `%pV` and `%pad` would print the wrong thing, and every `%p` would show a kernel
  address.
- It knows `h`, `l`, `ll`, `L` and `z` only (`:344-354`). `hh`, `j` and `t` fall to
  `default` (`:441-449`): the letter is printed, and its argument isn't taken. Every later
  conversion then reads the wrong argument. A `%s` after it can read an integer as a
  pointer.
- It honours `%n`, which writes to memory (`:414-422`). Linux refuses it: "Since %n poses a
  greater security risk than utility" (`lib/vsprintf.c:2789-2793`).
- `%f` takes a `double` (`:392-400`).
- `%s` of an error pointer reads through it. Only `NULL` is caught (`:375-376`).

**So Linux's format strings never reach it.** The layer formats with Linux's own code, and
hands RenkuOS only the finished text, as `dprintf("%s", text)`. `dprintf` is the exported
call (`headers/os/drivers/KernelExport.h:204`).

**The formatter: Linux's `lib/vsprintf.c`, adapted** (GPL-2.0-only, as the original; the
layer's `lib/vsprintf.c`, its header kept):
- **Why not unchanged:** it includes clk, OF, networking, block devices, credentials, and
  `../mm/internal.h` for the page-flag names (`lib/vsprintf.c:20-58`). Most of the kernel
  would come with it, for extensions amdgpu doesn't use.
- **Why not RenkuOS's, or new code:** Linux's is the formatter this code was written
  against, and Linux's own test checks it. The adaptation keeps its functions as they are
  and removes whole cases. A new formatter would have to match it by testing alone.
- **Kept unchanged:**
  - `format_decode`, with its refusals. An unsupported conversion, `%n` or `%f`, warns once
    and stops the output there, because "the remaining specifiers and arguments would be
    out of sync" (`:2814-2816`, `:2964-2974`);
  - `number`, `string`, `widen_string`, `error_string` and `check_pointer`. A pointer below
    the first page, or an error value, prints as `(null)` or `(efault)` and is not read
    (`:698-722`);
  - `vsnprintf`, `vscnprintf`, `snprintf`, `scnprintf`, `vsprintf`, `sprintf`.
  - *Corrected, while building:* `vsscanf`, `sscanf` and `simple_strto*` wait. They need
    `lib/kstrtox.c`, which includes `uaccess.h` for its `_from_user` functions, so they
    come with the user-copy design rather than with a stub of it.
  - Linux's decoder has no `j` length (`:2766-2772`), so `%j` is refused like `%n`. The
    compiled code has none.
- **`%p` extensions kept, as Linux has them:**
  - `%pe`, with `lib/errname.c`'s table (GPL-2.0);
  - `%ph` and its `C`, `D` and `N` forms;
  - `%pV`: a nested `vsnprintf` (`:1716-1729`);
  - `%p4cc`;
  - `%pad`, `%pap`. These print the bus or physical address in full, as on Linux;
  - `%ptS`, with `p` only: seconds and nanoseconds (`:1988-2008`). `%ptR` and `%ptT`
    need a calendar, and print Linux's `(%pt?)`;
  - `%pE`, with `string_escape_mem` taken from `lib/string_helpers.c` (GPL-2.0-only) into
    the same file. That file's other functions need `fs.h` and `mm.h`.
- **`%pOF`:** `CONFIG_OF` is off (port config), so Linux's own path prints `(%pOF?)`
  (`device_node_string`).
- **`%pGg`:** Linux prints names from the memory manager's tables. The layer prints the
  value in hex. Its one use is an allocation failure in `drm_managed.c`.
- **Any other extension prints as a plain `%p`,** as Linux's `default` case does
  (`:2626-2627`). Linux's `case` lines for the removed extensions stay, as comments.

**Kernel addresses are not printed:**
- **A plain `%p`, and every unknown extension, prints `(____ptrval____)`.** This is Linux's
  own output when the hash key isn't ready yet (`:809-837`). NULL and error values still
  print as numbers, as on Linux.
  - Linux hashes the address with SipHash and a random key instead (`:758-806`). On
    RenkuOS, the key has no source yet:
    - `secure_random_value` was an MD4 hash of the time, thread, CPU and clock, so it could
      be predicted. Since hrev60072+3426 it also mixes in the CPU's random instructions and
      the random driver's entropy (`src/system/kernel/util/Random.cpp:242-270`), so it may
      serve as the key's source now; not looked into further;
    - the Yarrow generator offers no call to other kernel modules, only its device's `read`
      (`src/add-ons/kernel/bus_managers/random/driver.cpp:83-89`, `:320-334`).

    Hashing waits until a key source is designed. Until then, two `%p` in one message can't
    be told apart.
  - **Why it matters on RenkuOS:** the kernel's own base is fixed at
    `0xffffffff80000000` (`headers/private/kernel/arch/x86/arch_kernel.h:40`). *Not
    verified:* who can read the syslog. `syslog_daemon` isn't in the RenkuOS clone's
    sparse checkout.
- **`%ps` and `%pS` print `amdgpu+0x<offset>`** when the address is inside the add-on's own
  image, and `(____ptrval____)` otherwise.
  - Linux without `kallsyms` prints the address itself (`:1011`).
  - RenkuOS's symbol lookup is for the kernel debugger. It runs without the image lock
    (`src/system/kernel/elf.cpp:1823-1840`, the lock commented out), so calling it while
    add-ons load and unload would race.
  - The offset names the function with `addr2line` against the add-on's file. It is
    printed as Linux's `special_hex_number`, 16 digits. Where the image's bounds come
    from is *to check at link*; until then the RenkuOS side calls no address the
    add-on's, so none is printed.

**`_printk` and its kin** (`include/linux/printk.h:149-165`), the layer's (MIT, apart from
the formatter):
- **Levels:**
  - `KERN_<n>` is the start-of-header byte and a digit;
  - the layer drops it, and prefixes `amdgpu: `, with the level's word for warnings and
    worse;
  - `KERN_CONT` gets no prefix, so a continued line stays one line in the syslog.
  - *Corrected, 2026-12-05, found by the `print_hex_dump` test:* the level is read from
    the formatted text, not the format, as Linux reads it. A caller may pass the level as
    an argument: `print_hex_dump` calls `printk("%s%s%.8x: %s\n", level, ...)`
    (`lib/hexdump.c:300`), and Linux formats first for that reason
    (`kernel/printk/printk.c:2302-2306`). Every header at the start is dropped; the first
    level counts, and a `KERN_CONT` among them continues the line (`:2187-2212`,
    `:2231-2238`). The layer had read the format, so those lines came out as warnings
    with the raw header bytes in the text.

  `pr_debug` and `dev_dbg` compile to nothing (`DYNAMIC_DEBUG` off). DRM's debug messages
  run only when the `drm.debug` mask asks for them, and it starts at 0
  (`include/drm/drm_print.h:144-165`).
- **The buffer:**
  - one per CPU and nesting level, two levels deep, 1,024 bytes each;
  - *Corrected, while building:* static, for RenkuOS's most CPUs, `SMP_MAX_CPUS`, 64
    (`headers/private/kernel/boot/platform/efi/platform_kernel_args.h:21`). Each has
    192 bytes kept before the message for the layer's own head (a newline, the two
    notices of dropped messages and the prefix), so a line is written at once: 152 KiB
    in all. They then exist before anything else, and don't wait for the allocator's
    design. The RenkuOS side checks the count against the bridge's;
  - formatted and printed with interrupts off, so nothing else on that CPU uses it.
  - A warning from inside the formatter (an unsupported conversion) prints at the second
    level. A third level is dropped and counted.
  - Not on the stack: the kernel stack is 16 KiB (`headers/private/kernel/kernel.h:70-71`)
    and amdgpu's call chains are deep. Its overflow ends in a double fault, on its one
    guard page (`:63-68`, `:76-77`).
  - 1,024 is also `dprintf`'s own limit (`src/system/kernel/debug/debug.cpp:122-124`).
- **`dprintf`'s cost:**
  - serial output is on by default (`debug.cpp:91`, `:1805-1806`);
  - it is written byte by byte, with interrupts off, polling the port for each character at
    115,200 baud (`arch/x86/arch_debug_console.cpp:62`, `:89-102`, `:413-430`). That is
    about 87 µs a character, about 9 ms for a 100-character line.
  - *Not verified:* whether the AMD test machine has a serial port. Without one, the first
    character times out and serial output stops (`:92-97`).
- **Messages a program can cause are limited:**
  - those printed on a thread of a team other than the kernel's share one limit.
    `team_get_current_team_id` and `team_get_kernel_team_id` tell which
    (`headers/private/kernel/team.h:32-33`). These are the ioctl paths;
  - the limit is Linux's default, 10 in 5 seconds (`include/linux/ratelimit_types.h:9-10`);
  - when messages pass again, one line gives the count dropped;
  - kernel threads are not limited: start-up, reset, work items and interrupts.
- **`dev_printk` and friends:**
  - `_dev_err` and the rest (`include/linux/dev_printk.h:34-56`) are defined in
    `drivers/base/core.c`, which isn't imported;
  - the layer prints Linux's `"%s %s: "` prefix, driver and device name, then the message
    through `%pV`;
  - the device name waits for the layer's `struct device`.
- **Taken unchanged once their dependencies exist:**
  - `lib/ratelimit.c`, with jiffies (time design);
  - `lib/kasprintf.c`, with `kmalloc`;
  - `lib/hexdump.c`, for `print_hex_dump`, and `lib/errname.c`. Both include
    `linux/kernel.h`. *Done, 2026-12-05* (§3.11): taken unchanged, and their blocks left
    the layer's `vsprintf.c`.

  All are GPL-2.0. The program-thread limit doesn't wait for `lib/ratelimit.c`: it is
  the layer's own, on `system_time()`, with Linux's numbers.
- **`linux/kernel.h`:** designed in §3.11.
- **`warn_slowpath_fmt` and `renku_linux_panic`** (§3.9) use the same path:
  - a warning prints the file, the line, the caller as `%pS`, and the message;
  - `panic` formats its message into a buffer of its own, then calls RenkuOS's `panic`
    with `"%s"` in a loop that never ends.

**Tests (host, part 1):**
- the cases of Linux's own `lib/tests/printf_kunit.c` (GPL-2.0-only) for every conversion
  kept, with their expected strings. *Corrected:* the file can't run unchanged, since it
  needs KUnit, `kernel.h`, `mm.h` and networking, so its cases are taken, with their
  lines, and checked as its `do_test` checks them;
- every `%p` extension in the list above;
- `%n`, `%f` and an unknown conversion stop the output, with one warning;
- `hh` and `t` take their argument; `j` is refused (*corrected*: Linux has no `j`);
- error pointers and pointers below the first page print without being read;
- output is cut at the buffer, and the would-be length returned, for every size from 0 up;
- a warning raised inside the formatter, at the second level.

### 3.11 `linux/kernel.h`, and what the build refuses (part 1 design)

`linux/kernel.h` is includes and macros (`include/linux/kernel.h:14-40`); almost every
amdgpu file reads it. The layer takes it unchanged, with its chain: `bitops.h` and x86's
`asm/bitops.h`, the generic bitops, `log2.h`, `asm/asm.h`, `objtool.h` and the rest, each
listed with its reason in the dev tree's `config/taken-headers.tsv`. What needed a
decision:

- **A kernel header the port lacks became the uapi one, silently.** *Found 2026-12-05.*
  The port has a subset of Linux's kernel headers, in Linux's include order: kernel
  headers, then uapi. So before `kernel.h` was taken, `#include <linux/kernel.h>`
  compiled as `include/uapi/linux/kernel.h`, with no error. The import now writes
  `untaken/`, which comes between the two in the include order: an `#error` for each
  kernel header the port hasn't taken whose name a copied uapi header shares. No object
  built before was affected: the build's dependency files show each uapi header reached by
  its explicit `uapi/` path.
- **`asm/asm-offsets.h`** is generated by Linux's build from its structure layouts
  (`Kbuild:26-35`), and `asm/asm.h` includes it (`arch/x86/include/asm/asm.h:127-131`). Of
  the 83 names Linux's build generated for M1's configuration, the C headers under
  `include/` and `arch/x86/include/` use two: `EXTABLE_SIZE`, for the exception table
  (`asm.h:139`, `:187`, `:196`), and `ALT_INSTR_SIZE`, for alternatives
  (`alternative.h:150`, `:307`). The layer's `asm-offsets.h` defines neither, and refuses
  to be given them. Then code that emits either section doesn't assemble: tried with an
  `_ASM_EXTABLE` entry, the host's assembler stops with "bad or irreducible absolute
  expression".
  - **Why that matters for security:** Linux's own user-copy code reads a program's
    pointer in inline assembly with an exception-table entry, so that a bad pointer gives
    `-EFAULT`. RenkuOS doesn't search an add-on's Linux table, so on RenkuOS the same
    fault would not be fixed up, and a program could crash the kernel with a bad pointer.
    The user-copy design uses RenkuOS's `user_memcpy` instead (AGENTS.md §9); the refusal
    makes sure no Linux user copy slips in through a header.
- **The layer's `alternative.h`** now includes what Linux's does
  (`arch/x86/include/asm/alternative.h:5-9`): x86's `bitops.h` takes `__ASM_SIZE` from
  `asm/asm.h` through it.
- **`hweight`:** x86's `arch_hweight.h` chooses between a call and `popcnt` with
  `ALTERNATIVE` (`arch/x86/include/asm/arch_hweight.h:19-20`), which the layer refuses
  (§3.8). The layer's is Linux's generic one, `asm-generic/bitops/arch_hweight.h`, over
  `lib/hweight.c`, unchanged. Linux's x86 build doesn't build that file, so the import
  builds it with `lib/ctype.o`'s command. The cost is a call where Linux may use `popcnt`.
  Whether every CPU RenkuOS runs on has `popcnt` was not checked, so it isn't assumed.
- **Configuration rows** for every option the chain tests, each with its reason. The ones
  that change behaviour:
  - **Preemption:** RenkuOS's kernel reschedules after an interrupt whatever mode the
    interrupt came from (`src/system/kernel/arch/x86/arch_int.cpp:265-280`), so kernel
    code is preempted, as with Linux's full preemption. `might_resched()` is then nothing
    (`kernel.h:66-69`). `might_sleep()` checks nothing either: `DEBUG_ATOMIC_SLEEP` is off,
    as in Linux's build (`kernel.h:129-139`).
  - **Static calls off:** a static call patches code. Without `HAVE_STATIC_CALL`, Linux's
    generic one is a call through a pointer in the key
    (`include/linux/static_call_types.h:94-101`, `include/linux/static_call.h:286`).
  - `TRACING`, `DYNAMIC_FTRACE` and `KPROBES` off: RenkuOS has none of them.
    `trace_printk` prints nothing. Tracepoints, which amdgpu uses, are a design of their
    own.
  - `FRAME_POINTER` on, as the port builds (§7).
- **What the build refuses: sections RenkuOS doesn't process.** Linux's module loader
  reads named sections of a module: its exception table, static keys, static calls,
  per-CPU data, parameters, tracepoints and more (`kernel/module/main.c:486`, `:2092`,
  `:2672-2788`). x86 also patches alternatives and objtool's call sites
  (`arch/x86/kernel/module.c:237-251`). RenkuOS's loader does none of this, so an object
  with such a section would load and then misbehave. The dev tree's
  `tools/check-sections.py` runs after every compile, reads the object's section table,
  and refuses it, naming the section and the reason, from `config/refused-sections.tsv`.
  - The list holds the loader's sections with their lines. The ones still to design are
    refused until their design: per-CPU data, module parameters, `.modinfo` (where
    `MODULE_FIRMWARE`'s names are), tracepoints and SRCU.
  - Not refused: `.data..once` (`WARN_ONCE`'s flags, plain data); `.noinstr.text` (code,
    which Linux only records the bounds of, `main.c:2703`); `.discard.*`, which Linux's
    link drops. *To check at link:* what RenkuOS's add-on link does with each.
- **`lib/errname.c` and `lib/hexdump.c`** are taken unchanged now that `kernel.h`
  compiles. Their blocks have left the layer's `vsprintf.c` (§3.10).

**Tests (host):** §9, the bit helpers and the section check.

### 3.12 The headers the ported code reads, in order (part 1 design)

The ported files include 180 Linux headers directly that the port hasn't got yet (the
`#include` lines of `linux/drivers`, `include/drm`, `include/video` and `include/media` in
the dev tree, 2026-12-05). Through `drm_gem.h`, even `drm_exec`, the smallest module,
reaches 457 in Linux's own build, most of the kernel's: scheduling, signals, files,
quotas, sockets. The layer doesn't follow that chain. It takes Linux's self-contained
helpers unchanged, and writes the headers that describe Linux's own kernel objects
(`fs.h`, `sched.h`, `mm.h`, `device.h`) with only what the ported code uses (§3.1). The
groups, in the order they are designed, each needing those before it:

1. **Data structures** (done for lists, below): lists, red-black trees, bitmaps, sort,
   hashing, xarray and idr (§3.17, with per-CPU variables).
2. **Memory:** `slab.h`, `gfp.h`, `vmalloc.h`, the part of `mm.h` used, DMA mapping and
   scatterlists (§3.4).
3. **Time:** `ktime.h`, `delay.h`, jiffies (§3.15). Timers go with group 4.
4. **Threads and waiting:** `current`, `sched.h`, wait queues, completions, workqueues,
   kthreads, RCU, seqlocks, rw semaphores. Designed in parts (§3.16); task identity first (§3.16.1).
5. **The device model:** `device.h`, `pci.h`, `module.h` and parameters, `firmware.h`,
   ACPI, DMI, power management, `i2c.h`, backlight. Designed in parts (§3.18). With sysfs
   off, Linux's `device.h` turned out takeable unchanged, so the layer doesn't write it
   (§3.18.1).
6. **Files, fences and user copy:** `fs.h`, `file.h`, `dma-fence`, `dma-resv`, `dma-buf`,
   `sync_file`, `uaccess.h`. Each gets its threat note first (AGENTS.md §9).
7. **Stubs that only hide** (§3.2): debugfs, tracepoints, dynamic debug.

**Group 1, lists, taken unchanged:** `list.h`, `poison.h`, `llist.h` with `lib/llist.c`,
`list_sort.h` with `lib/list_sort.c`, `hash.h`, `sizes.h`, `units.h`, `nospec.h`,
`bitmap.h`, `find.h`, `bitmap-str.h`, `sort.h`, `bsearch.h`.
- `CONFIG_ILLEGAL_POINTER_VALUE` is x86-64's `0xdead000000000000`
  (`arch/x86/Kconfig:1585-1588`). `list_del` leaves pointers based on it
  (`include/linux/poison.h:12-13`), which are non-canonical with 4- and 5-level paging
  (`Documentation/arch/x86/x86_64/mm.rst:47`, `:117`). So a use after `list_del` faults
  rather than reading memory. *Not checked:* whether RenkuOS turns on linear address
  masking (`LAM_SUP`), which would relax that (`mm.rst:51`).
- `lib/sort.c`, `lib/bsearch.c`, `lib/bitmap.c` and `lib/find_bit.c` are built by Linux
  too, and wait for headers of later groups: `sched.h` (`cond_resched`), `kprobes.h`,
  `device.h`, `slab.h`, `random.h`.
- Red-black trees wait for RCU (`rbtree.h` includes `rcupdate.h`, `include/linux/rbtree.h:24`).

**Tests (host):** §9, the lists.

**`kgdb.h`** (2026-12-07), which stopped 537 files on the VM, all through DC's
`os_types.h:31`. The ported code reads only `in_dbg_master()` (`drm_util.h:64`);
`kgdb_breakpoint()` is used only under options that are off (`DEBUG_KERNEL_DC`,
`os_types.h:75-79`; `KGDB`, `spl_debug.h:8-13`). Linux's header includes `kprobes.h`
(`kgdb.h:17`), which brings `ftrace.h`, `objpool.h` and `rethook.h`. So the layer's
`kgdb.h` has Linux's includes but that one, and its lines for `KGDB` off (`:350-354`) as
a marked block. FreeBSD's LinuxKPI has an empty file
(`freebsd-src-15.1.0/sys/compat/linuxkpi/dummy/include/linux/kgdb.h`); OpenBSD's defines
`in_dbg_master` only (`openbsd-src/sys/dev/pci/drm/include/linux/kgdb.h`). The 554 display
files on the host census then stop at `i2c.h`, the device model (group 5).

**`asm/ioctl.h` and `average.h`** (2026-12-07). `drm.h:23` includes `<asm/ioctl.h>`,
which Linux's x86 build generates as a one-line wrapper of `<asm-generic/ioctl.h>`
(`arch/x86/include/generated/uapi/asm/ioctl.h` in Linux's build); in a kernel build that
is `include/asm-generic/ioctl.h`, which adds a compile-time check of each ioctl's argument
size (`:7-15`) to the uapi encoding. The layer's wrapper is the same, over both headers
taken unchanged. `average.h` (`DECLARE_EWMA`, over `bug.h` and `log2.h`) is taken
unchanged. On the host census the 170 files that stopped at `asm/ioctl.h` then stop at
`dma-fence.h` (group 6, which §3.1 keeps from Linux's GPL-only fence files).

### 3.13 `kmalloc`, `kfree` and `vmalloc` (part 1 design)

The ported code calls `kfree` 1,674 times, `kzalloc_obj` 940, and `kvfree`, `kcalloc`,
`kmemdup`, `krealloc`, `vmalloc`, `kmem_cache_*` and 7.3's other `*_obj` forms
(`#include` lines and calls counted in the dev tree, 2026-12-05).

**What RenkuOS's kernel offers, and its limit:**
- `malloc_etc`, `memalign_etc` and `free_etc`, with `HEAP_DONT_WAIT_FOR_MEMORY` and
  `HEAP_DONT_LOCK_KERNEL_SPACE` (`headers/private/kernel/heap.h:18-30`, `:48-51`). They
  serve sizes up to 16 KiB from object caches, one per size class, and larger ones from
  the memory manager (`src/system/kernel/slab/allocator.cpp:39-49`, `:92-123`). A
  power-of-two class is aligned to its size (`:198`); the others to 8 bytes
  (`slab/slab_private.h:17`).
- **They may sleep, whatever the flags.** An allocation takes the depot's read-write lock,
  then may take the cache's mutex (`slab/ObjectDepot.cpp:269`, `slab/Slab.cpp`'s
  `object_cache_alloc`; `slab/ObjectCache.h:46`). A free takes the same. A debug kernel
  panics when either lock is taken with interrupts disabled (`locks/lock.cpp:539`, `:745`).
- `deferred_free` may be called with interrupts disabled. It puts the block on a list
  under an interrupts-off spinlock, and a kernel daemon frees it about once a second
  (`src/system/kernel/heap.cpp:81-89`, `:108-112`).

**What Linux allows that this doesn't:** `GFP_ATOMIC` and `GFP_NOWAIT` allocations under a
spinlock or in an interrupt handler (`include/linux/gfp_types.h:370`, `:373`; neither has
`__GFP_DIRECT_RECLAIM`, `gfp.h:20-23`), and `kfree` from any context. The ported code has
about 20 such allocations: amdgpu's PASID and VMID tables under spinlocks
(`amdgpu_ids.c:127`, `:370`, `:430`, `:483`), the display interrupt code
(`amdgpu_dm_irq.c:638`, `:1935`, `:1942`, `:2310`, `:2316`; `amdgpu_dm_crtc.c:381`),
`drm_gem.c:498` under the handle table's spinlock, and others. Every layer spinlock
disables interrupts (`layer/src/renku/lock.cpp`, `renku_spin_lock`; §3.7), so "may not
sleep" is "interrupts are disabled" in the layer.

**The design:**
- **`kmalloc` looks at where it is called from,** not only at its flags:
  - interrupts enabled: `memalign_etc`, with `HEAP_DONT_WAIT_FOR_MEMORY` when the flags
    don't allow blocking. It may still wait for a lock briefly, which Linux's doesn't
    (`GFP_NOWAIT` and `GFP_ATOMIC` "are guaranteed to never block on a sleeping lock",
    `include/linux/gfp.h:33-34`); that matters only inside RCU read sections, which are
    designed in group 4.
  - interrupts disabled, and flags that don't allow blocking: the **atomic reserve**. It is
    blocks of a few size classes, allocated in advance from a thread, held under a layer
    spinlock. When a class runs low, a kernel thread refills it. An empty class, or a size
    above the largest, fails with `NULL`, which Linux's callers of `GFP_ATOMIC` handle,
    since it may fail on Linux too. The class sizes are *to measure at bring-up*: the
    largest object allocated atomically (`struct dc_stream_state`, `dc_stream.c:218`) is
    to be measured, not guessed. *As built (2026-12-06):* eight classes, 64 to 8,192
    bytes, eight blocks each, each block aligned to its class size, so Linux's alignment
    promise holds. The layer's kernel daemon refills them every tenth of a second
    (`register_kernel_daemon`, `headers/os/drivers/KernelExport.h:227-228`), and so does
    any blocking `kmalloc` that finds one low. An empty class fails; a larger one isn't
    taken instead.
  - interrupts disabled, and flags that allow blocking: a bug in the caller (Linux's
    "sleeping function called from invalid context"). The layer warns once and fails with
    `NULL`, rather than letting RenkuOS panic or deadlock.
- **`kfree`:** `free_etc` with interrupts enabled; `deferred_free` with interrupts disabled.
  A block from the reserve is an ordinary heap block, so it frees the same way. `NULL` and
  `ZERO_SIZE_PTR` are ignored, as Linux does (`slab.h:271`). Any other pointer must be in
  the block table (below), or it is refused with a warning and nothing is freed.
- **The block table** (*added when implementing, 2026-12-06*): the layer lists every block
  it hands out, `kmalloc`'s and `vmalloc`'s, with the size asked for and, for `vmalloc`,
  the area. `krealloc`, `ksize` and `kvrealloc` need a block's size, and RenkuOS's heap
  offers no way to ask it (`headers/private/kernel/heap.h:15-46`). Its own `realloc_etc`
  reads it from `MemoryManager::GetAllocationInfo` (`src/system/kernel/slab/allocator.cpp:263`),
  which only the kernel's own `src/system/kernel/slab/MemoryManager.h:57` declares;
  `realloc_etc` also allocates without alignment (`allocator.cpp:272`) and panics on a
  pointer it doesn't know (`:264-267`). So:
  - The table is 16 shards, each an open-addressing hash table with linear probing and
    deletion by backward shift, under its own layer spinlock, so it works with interrupts
    disabled. A shard grows, from the heap, when it is over half full, and only where the
    heap may be called. With interrupts disabled, an insertion into a shard past seven
    eighths fails, and so does the allocation.
  - `ksize` gives the size asked for, and `kmalloc_size_roundup` the size itself: a block
    holds exactly what was asked. Linux's callers may then use less than on Linux, never
    more.
  - `krealloc` follows Linux's rules (`mm/slub.c:6874-6973`): to a smaller size, the
    block stays and the bytes given up are zeroed; to a larger one, a new block, the
    contents copied, the old one freed; on failure, the old block is left as it was.
  - `kfree`, `vfree`, `ksize` and `krealloc` look the pointer up first. A pointer not in
    the table (one the layer never gave, a second free, a pointer inside a block), or of
    the other kind (`kfree` of `vmalloc`'s, `vfree` of `kmalloc`'s), is refused with a
    warning, and nothing is freed. Linux would corrupt its heap in some of these cases.
- **Alignment:** Linux promises 8 bytes (`slab.h:622`), the size's own alignment for a
  power-of-two size, and otherwise the largest power of two that divides the size
  (`Documentation/core-api/memory-allocation.rst:146-150`): 32 bytes for a 96-byte
  block. RenkuOS's non-power-of-two classes give 8. So the layer asks `memalign_etc` for
  that largest power-of-two divisor whenever it is over 8. RenkuOS then takes the next
  power-of-two class, which is aligned to its size (`allocator.cpp:94-103`), or makes the
  memory manager align above 16 KiB (`:104-107`). Some memory is wasted, and Linux's
  promise is kept.
- **Every allocation is zeroed** (Linux's `init_on_alloc`, off in Linux's build). A block
  never shows what was there before, so an uninitialised field copied to a program can't
  leak kernel data. The cost is a `memset`. *For the person to confirm* (§10).
- **Largest size:** Linux's `KMALLOC_MAX_SIZE` (`slab.h:667-673`) is kept: above it,
  `kmalloc` warns and fails, as Linux does. Sizes are computed by Linux's own
  overflow-checked macros (`kmalloc_array`, `__alloc_objs`, `slab.h:1087-1223`), kept
  unchanged.
- **`vmalloc`:** a kernel area, `B_ANY_KERNEL_ADDRESS`, `B_FULL_LOCK`, readable and
  writable by the kernel only, never `B_CLONEABLE_AREA` (`headers/os/kernel/OS.h:73-106`;
  `KernelExport.h:126-127`). No program can clone it (`vm/vm.cpp:2857-2864`; R9).
  - The layer keeps its own table of the areas it made: the block table, with each
    area's id. `vfree` and `is_vmalloc_addr` look an address up there. So a wrong pointer
    can never delete an area the layer didn't make; it warns instead.
  - `vfree` with interrupts disabled queues the area for a thread to delete, as Linux
    defers it from an interrupt (`mm/vmalloc.c:3488-3490`, `vfree_atomic` `:3424`). *As
    built:* the queue's link is written into the area itself, which stays mapped until
    the layer's daemon, or the next `vmalloc`, deletes it.
  - The area's pages are cleared, since `CREATE_AREA_DONT_CLEAR` isn't given
    (`vm/vm.cpp:1902-1903`), and flags that don't allow blocking add
    `CREATE_AREA_DONT_WAIT` (`headers/private/kernel/vm/vm.h:30`, `vm.cpp:2034`).
  - `is_vmalloc_addr` answers for the start of a block, which is how `kvfree` asks.
    `ttm_pool.c:215` asks it of an address from `dma_alloc_attrs`, so that use is designed
    with DMA (§3.14).
- **`kvmalloc`:** Linux's rule: `kmalloc` first, without retrying or warning above a page;
  then, only above a page, `vmalloc`; above `INT_MAX`, fail (`mm/slub.c:6976-7047`).
  `kvfree` sends each to its own free.
- **`kmem_cache`:** four in the ported code, each made with `KMEM_CACHE`
  (`amdgpu_sync.c:499`, `amdgpu_ring_mux.c:163`, `sched_fence.c:38`,
  `drivers/gpu/buddy.c:1623`), none `SLAB_TYPESAFE_BY_RCU` and none with a constructor.
  *Corrected:* the first version of this note counted three. So a cache is a size and an
  alignment over `kmalloc`. Its objects are freed like any block. A
  `SLAB_TYPESAFE_BY_RCU` cache would need more, and is refused at creation with a
  warning. A cache with a constructor, refused at first, is designed in §3.17 for the radix
  tree's. `SLAB_HWCACHE_ALIGN` follows Linux's
  `calculate_alignment` (`mm/slab_common.c:128`), with `cache_line_size()` 64:
  `ARCH_HAS_CACHE_LINE_SIZE` (`arch/x86/Kconfig:76`) is off, because x86's reads the CPU's
  through `boot_cpu_data` (`arch/x86/include/asm/processor.h:237`), so it is
  `L1_CACHE_BYTES` (`include/linux/cache.h:104`) from `X86_L1_CACHE_SHIFT` 6, as in
  Linux's build. *Not read on hardware.* The layer's `kmem_cache_create` keeps Linux's three
  forms unchanged (`include/linux/slab.h:393-403`, `:440-452`, `:479-483`).
- **The headers:** `gfp_types.h` and `cache.h` taken unchanged, for the flag values and
  the cache line. `slab.h`, `gfp.h`, `vmalloc.h` and `alloc_tag.h` are the layer's own;
  `alloc_tag.h` keeps only `alloc_hooks`, which with allocation profiling off is its
  argument (`include/linux/alloc_tag.h:240-271`). Linux's pull in RCU, workqueues, per-CPU reference counts and
  memory zones (`include/linux/slab.h:15-24`, `gfp.h:5-11`). The layer's keep Linux's
  macros for sizes and the `*_obj` forms, unchanged and marked (GPL-2.0), and declare the
  layer's functions. `kfree_rcu` comes with RCU (group 4).
- **The duplicators** that Linux's `string.h` declares (`kmemdup`, `kstrdup` and the
  others, `mm/util.c:43-196`) follow Linux's rules. Two differ: `kstrdup_const` always
  copies, where Linux returns a string in its read-only data itself (`:99-105`); and
  `kfree_const` skips any address in the add-on's own image, where Linux skips its
  read-only data (`:43-47`). So a caller may still pass it a string constant.
- **Stopping:** `renku_slab_exit`, after the driver's last free, gives back the reserve and
  the table's grown storage, and reports in the log any block the driver left.
- **Not in this part:** pages, `vmap`, `vmalloc_to_page`, DMA mapping (§3.14).

**What a hostile program could do, and the answer** (AGENTS.md §9; R9):
- *Read stale kernel data through an uninitialised field:* every block is zeroed.
- *Make a size overflow:* Linux's checked macros are kept; the layer adds no unchecked
  multiplication.
- *Exhaust memory through an ioctl:* the ioctls are later milestones, and amdgpu's own
  limits apply. Not in M1, which offers none.
- *Get a wrong pointer freed:* `kfree`, `vfree`, `ksize` and `krealloc` act only on blocks
  in the block table, of their own kind; anything else is refused with a warning.

**Tests (host):** each context rule, with the harness's interrupts flag; the reserve
emptied and refilled; zeroing; alignment for every size up to 64 KiB, against the largest
power-of-two divisor; the largest
size; `vfree` of an address not the layer's; `kvmalloc` on both sides of its threshold.
*As built:* §9, `test_slab`.

### 3.14 Pages, `vmap` and DMA mapping (part 1 design)

The memory the GPU reads and writes. M1 uses it only inside the kernel (rings, firmware,
page tables, the GART's dummy page); programs map buffers from M3. The design keeps M0's
rule for that later step (M0 §6.1): a page a program ever mapped never goes back to a pool.

**What the ported code asks for** (P1's undefined symbols, `captures/2026-12-04-p1/out-dc/undef-all.txt`;
calls in the dev tree, 2026-12-06):
- **Pages:** `alloc_pages` and `alloc_pages_node` from TTM's pool, from the largest order
  down (`drivers/gpu/drm/ttm/ttm_pool.c:162-227`, `:812-838`), up to `MAX_PAGE_ORDER` 10,
  4 MiB (`include/linux/mmzone.h:31`); TTM's zeroed dummy page, below 4 GiB if it can be
  (`ttm_device.c:102-107`); `__free_pages`. TTM keeps the order in `page->private`
  (`ttm_pool.c:194`) and walks a block's pages as `p + i` (`:335`), so the descriptors of
  one block are an array. The fields used are `private` and `lru`.
- **Kernel addresses:** `page_address`, and `kmap` for a one-page buffer
  (`ttm_bo_util.c:368`); `vmap` for longer ones (`:376`, `:545`), and `vunmap`.
- **DMA:** `dma_set_mask_and_coherent` (`gmc_v12_0.c:918`), `dma_map_page` (`ttm_pool.c:303`),
  `dma_alloc_coherent` for the interrupt handler's software ring, which RDNA4 makes
  (`amdgpu_ih.c:65`, `ih_v7_0.c:626`), `dma_map_sgtable` (`amdgpu_ttm.c:838`),
  `dma_addressing_limited` (`amdgpu_ttm.c:2127`), `dma_map_resource`, scatter tables.
- **Caching:** `set_pages_wb`, `set_pages_array_wc`, `_uc` and `_wb` (`ttm_pool.c:246-281`).
- **Lookups:** `virt_to_page` (`ttm_pool.c:218`, `amdgpu_gart.c:245`) and
  `vmalloc_to_page` (`ttm_pool.c:216`). `pfn_to_page` is used only in debugfs code
  (`amdgpu_ttm.c:2775-2981`), which isn't built (§2).
- Linux's own x86 inlines for these read `vmemmap_base`, `page_offset_base` and
  `phys_base` (P1): one descriptor for every page of RAM, and a map of all of it. The layer
  doesn't copy that; it writes its own `mm.h` part, `page.h` and `dma-mapping.h` (§3.12).

**What RenkuOS offers a kernel add-on:**
- `create_area_etc` (`headers/private/kernel/vm/vm.h:75-79`) makes a kernel area that is
  physically contiguous (`B_CONTIGUOUS`), below an address and aligned
  (`vm/vm_types.h:51-62`); `vm_page_allocate_page_run` honours both
  (`src/system/kernel/vm/vm_page.cpp:3027-3058`). Its pages are cleared unless
  `CREATE_AREA_DONT_CLEAR` is given (`vm.cpp:1902-1903`).
- **It may sleep, even with `CREATE_AREA_DONT_WAIT`.** That flag bounds only the memory
  commitment (`vm.cpp:2034-2036`). The run allocator then reserves its pages with the
  waiting call (`vm_page.cpp:3064`), and the address space lock is a sleeping lock.
- **A failed run writes a line to the syslog** (`vm_page.cpp:3101-3106`). TTM expects large
  blocks to fail quietly and steps down one order at a time (`ttm_pool.c:833-842`), so a
  fragmented machine logs up to ten lines per buffer.
- `vm_map_physical_memory_vecs` (`vm.h:99-101`; `vm.cpp:2393-2486`) maps a list of
  physical ranges into one area. It refuses a memory type (`:2406`), so the mapping has the
  area's default, 0, which the x86_64 page tables make write-back
  (`arch/x86/paging/64bit/X86PagingMethod64Bit.h:167-184`), and it registers no
  memory-type range, so M0 §6.5's conflict check isn't reached. RenkuOS maps I/O buffers in
  RAM this way (`device_manager/IORequest.cpp:176-181`). Its cache is a device cache
  (`vm.cpp:2428`), which holds no reference to the pages.
- `area_for` (`headers/os/kernel/OS.h:105`) finds the area holding an address.
  `vm_page_max_address` (`vm_page.h:56`; `vm_page.cpp:3314-3317`) is the end of RAM, as
  Linux's `max_pfn` is.

**The design:**
- **A block is an area.** Each `alloc_pages` of order *n* makes one kernel area,
  `B_CONTIGUOUS`, of 2^*n* pages:
  - physically aligned to its size, as Linux's buddy blocks are (`mm/page_alloc.h:163-179`),
    and virtually too, which `dma_alloc_coherent` promises
    (`Documentation/core-api/dma-api-howto.rst:450-455`);
  - below 4 GiB for `GFP_DMA32`; other zone flags (`GFP_DMA`) are refused;
  - readable and writable by the kernel only, never `B_CLONEABLE_AREA`;
  - always cleared, which `__GFP_ZERO` asks and §3.13 does for every block.
- **Interrupts must be on.** With interrupts off, `alloc_pages` warns once and fails, as
  `kmalloc`'s blocking case does (§3.13). No ported code allocates pages with
  `GFP_ATOMIC` (dev tree, 2026-12-06). Above `MAX_PAGE_ORDER` it warns and fails, as Linux
  does (`mm/page_alloc.c:5340`).
- **The descriptors:** with the area, the layer allocates an array of 2^*n* layer
  `struct page`, with a header for the block: its area, kernel address, physical address,
  order and number of `vmap` mappings. A `struct page` holds `private` and `lru` for TTM,
  and a pointer to its header. So `page_address`, `page_to_phys` and `page_to_pfn` are
  arithmetic; `kmap` and `kmap_local_page` are `page_address`, as on x86_64 without high
  memory; `PageHighMem` is false and `page_to_nid` 0.
- **The block table:** a table of the layer's blocks, keyed by area. `virt_to_page` asks
  `area_for` and then the table; an address outside a block warns and gives NULL.
  `vmalloc_to_page` warns and gives NULL: it is reached only when `dma_alloc_attrs` returns
  a vmalloc address (`ttm_pool.c:215-216`), and the layer's never does.
- **`__free_pages`** checks that the page is a block's first and the order its own. If not,
  or if a `vmap` still maps the block, it warns and leaves the block allocated: a leak,
  never a page freed under a mapping. Otherwise it deletes the area and the descriptors;
  with interrupts off, the layer's daemon does (§3.13).
- **Nothing is pooled.** TTM pools only uncached and write-combined pages on x86
  (`ttm_pool.c:427-452`), and amdgpu asks for those only with `CONFIG_X86_PAT`
  (`amdgpu_ttm.c:1210-1214`, §3.4). So every freed block goes back to RenkuOS. A
  program's clone of it (M3) keeps the pages with the cache until the program's mapping
  goes (M0 §6.1). `split_page` serves only TTM's swap-out (`ttm_pool.c:493-504`), which
  amdgpu never sets up (it doesn't call `ttm_tt_setup_backup`, `ttm_tt.c:548`); the layer's
  warns and does nothing, so freeing a part of a block is then refused.
- **Caching:** `set_pages_wb` and `set_pages_array_wb` succeed, since the pages are already
  write-back, the only type RenkuOS allows over RAM (§3.4). `set_pages_array_wc`, `_uc`
  and `set_memory_wc` fail with `-EINVAL` and don't change anything. amdgpu doesn't reach
  them (above).
- **`vmap`** takes only Linux's `VM_MAP` and `PAGE_KERNEL` (cached, which is all
  `ttm_prot_from_caching` passes for cached pages, `ttm_module.c:62-66`); anything else
  warns and fails. It fails for 0 pages, or more than RAM holds, as Linux does
  (`mm/vmalloc.c:3578`). Every page must be one of the layer's. Pages that are physically
  next to each other are merged into one range, and the ranges mapped with
  `vm_map_physical_memory_vecs` into the kernel, readable and writable, never executable
  (Linux maps them no-execute, `:3587`). Each block it maps counts the mapping. `vunmap`
  looks the address up in the layer's table of mappings, deletes the area and lowers the
  counts; any other address warns. Both need interrupts on, as Linux's do (`:3529`).
- **DMA, with no IOMMU** (R4 §2): Linux's direct mapping, without bounce buffers.
  - `dma_set_mask` and `dma_set_coherent_mask` keep Linux's rule (`kernel/dma/direct.c:725-746`,
    `kernel/dma/mapping.c:930-963`): 32 bits or more is accepted. The layer refuses a
    smaller mask (`-EIO`), where Linux accepts one that still covers RAM. That is stricter
    than Linux, and nothing in amdgpu asks for less (`gmc_v12_0.c:918`).
  - `dma_addressing_limited`: the mask is below the mask needed for the end of RAM
    (`direct.c:42-49`, `mapping.c:965-976`). Then amdgpu asks TTM for memory below 4 GiB
    (`amdgpu_ttm.c:2127`).
  - `dma_map_page`, `dma_map_resource`: the DMA address is the physical address, and it is
    checked as Linux's `dma_capable` does: the last byte is within the mask and the bus
    limit (`include/linux/dma-direct.h:137-157`). If not, it warns once and returns
    `DMA_MAPPING_ERROR` (`direct.c:668-722`), where Linux would try a bounce buffer.
  - `dma_map_sgtable`: the same per entry, and on a failure the entries already mapped are
    unmapped and `-EIO` returned (`direct.c:575-613`). Peer-to-peer entries are M3's.
  - Unmapping and the sync calls do nothing: x86 is coherent, and there's no IOMMU.
  - `dma_alloc_coherent`: a block, as above, of the smallest order that holds the size,
    below the coherent mask, zeroed. `dma_free_coherent` checks the address, handle and size
    against the block (`Documentation/core-api/dma-api.rst:66-68`), and warns and leaves
    it if they don't match. It needs interrupts on (`:70-71`).
  - `dma_max_mapping_size` is `SIZE_MAX`, as for a direct mapping without bounce buffers
    (`mapping.c:996-1004`, `direct.c:796-804`).
  - Whether amdgpu uses TTM's coherent path depends on `drm_need_swiotlb`
    (`drm_cache.c:180-208`), which reads `iomem_resource`: with the device model (group 5).
    The layer serves both paths.
- **Scatter lists:** `scatterlist.h` taken unchanged. Of `lib/scatterlist.c` (GPL-2.0-only),
  the port calls six functions: `sg_alloc_table`, `sg_free_table`,
  `sg_alloc_table_from_pages_segment` and the three `__sg_page_iter_*` (P1). Taking the
  file whole would bring Linux's I/O iterators (`bvec.h`, `uio.h`, `folio_queue.h`,
  `:7-14`), so the layer adapts those functions and the ones they call, each block marked
  with its lines, as for `vsprintf.c` (§3.10). Full-page tables come from
  `__get_free_page` (`:155-178`), which the layer gives from a block.
- **A scatter entry never crosses a block.** Linux merges pages whose frame numbers follow
  each other into one entry (`lib/scatterlist.c:419-426`, `:487-524`), and then walks the
  entry as `page + n` (`include/linux/scatterlist.h:606`). That holds in Linux because
  every page of RAM has its descriptor, in address order. The layer's descriptors are in
  address order only within a block, and two blocks can be neighbours in RAM. A merged
  entry would then walk off one block's array into other memory, without any error.
  Linux's merge also asks `zone_device_pages_have_same_pgmap` (`:423`), which keeps pages of
  different device-memory owners out of one entry (`include/linux/mmzone.h:1316-1331`). The
  layer's version of it answers whether both pages are in the same block. Entries are then
  shorter, never wrong. `page_range_contiguous`, which `sg_set_page` checks
  (`scatterlist.h:161`; `include/linux/mm.h:214-222`), answers the same way.
- **Memory totals:** TTM sizes its pools from `si_meminfo` and each node's managed pages
  (`ttm_device.c:81-97`, `ttm_pool.c:1468-1483`), and amdgpu its GTT and VM sizes
  (`amdgpu_ttm.c:2204`, `amdgpu_vm.c:2416-2417`, `amdgpu_device.c:1513-1514`). The layer
  answers from RenkuOS's `get_system_info` (`headers/os/kernel/OS.h:474-481`): all RAM as
  one node and one zone, `ZONE_NORMAL`, no high memory, and free memory as RenkuOS
  counts it (`vm_page.cpp:3259-3300`), which is approximate, as Linux's is.
- **Paging out and mapping into programs (M3)** need shmem, folios, `unmap_mapping_range`,
  `vmf_insert_pfn_prot` and `vm_get_page_prot` (P1). amdgpu reaches none of them but one in
  M1: there's no node to map from (§1), and no swap-out (above). At link they are functions
  that warn once and fail with the error Linux's callers already handle (`ERR_PTR(-ENOSYS)`
  from `shmem_file_setup`, `VM_FAULT_SIGBUS` from a fault), listed in §11 to be replaced at
  M3 (`layer/src/linux/paging.c`).
- **Correction (2026-12-13): `unmap_mapping_range` is reached in M1,** at every buffer
  move: `ttm_bo_handle_move_mem` calls `ttm_bo_unmap_virtual` (`ttm_bo.c:133`, `:1308-1314`),
  which calls `drm_vma_node_unmap`, which calls it for any buffer with an offset node
  (`drm_vma_manager.h:220-227`). It is therefore an empty function that succeeds, not
  one that warns: with no program mappings (no node in M1) there is nothing to revoke.
  **This is a security requirement for the display node (plan, phase 3):** once a program
  can map a buffer, the mapping must be revoked here when the buffer moves, or the program
  keeps a window onto memory that now belongs to something else. Phase 3's R9 note covers
  it before the mapping ioctl is written.

**What a hostile program could do, and the answer** (AGENTS.md §9; R9). None of it is
reachable in M1; it is designed now so that M3 doesn't have to undo anything:
- *Read another program's old data in a new buffer:* every block is cleared by RenkuOS when
  its area is made.
- *Keep a mapping after its buffer is freed, and see the pages reused:* blocks are never
  pooled, and RenkuOS keeps a cloned area's pages until the last mapping goes (M0 §6.1).
  Inside the kernel, a block with a `vmap` mapping is never freed.
- *Make the GPU reach memory it shouldn't, through a DMA address:* every address is
  checked against the device's mask. Which memory the GPU's page tables point at is
  amdgpu's own checking, kept unchanged.
- *Get a wrong pointer freed or unmapped:* `__free_pages`, `vunmap` and
  `dma_free_coherent` act only on the layer's own records; anything else is refused with a
  warning.
- *Overflow a size:* orders are bounded by `MAX_PAGE_ORDER`, `vmap` by the size of RAM,
  and sizes are computed in 64 bits from those bounds.

**As built** (pages, `vmap` and scatter tables, 2026-12-06; DMA mapping follows):
- **`virt_to_page` doesn't ask RenkuOS.** A block is aligned to its size in kernel space
  too, so the block holding an address starts at the address rounded down to the block's
  size. The layer tries each order, 0 to 10, in a table of blocks by address. So it works
  with interrupts disabled, and `area_for` isn't used.
- **A page pointer is believed only if its block is live.** The layer keeps every block in
  a second table, by its header. A page's block pointer is read once and then looked up
  there, and the page must lie in the block's array. A pointer to a freed block's page is
  caught unless the heap has given the same memory to a new block's descriptors, as in
  Linux.
- **Freeing with interrupts disabled** takes the block out of the tables at once, and
  leaves the area to the slab daemon (§3.13), through the same queue as `vfree`.
- **`vmap` checks every page under one hold of the layer's lock** and then counts the
  mapping in each block it touches, so no block is freed in between. A page that follows
  the one before in the same block needs no lookup. Pages that are neighbours in RAM are
  merged into one range.
- **DMA mapping waits for `struct device`** (group 5): amdgpu reads `dev->dma_mask` itself
  (`amdgpu_device.c:6126-6127`) and sets `dev->dma_parms` (`amdgpu_ttm.c:2120`). Its design
  is above.
- `renku_memory_info` reads RenkuOS's counters without a lock (`vm_page.cpp:3236-3247`).
  `get_system_info` would take the block cache's mutex (`block_cache.cpp:3070-3073`).
  So `freeram` counts cached pages too, which is more than Linux's "free". Nothing in M1's
  build reads it; `amdgpu_amdkfd.c` would, but KFD is off (§2).
- **Scatter tables** are `layer/src/linux/scatterlist.c`: six blocks of `lib/scatterlist.c`
  unchanged (`:119-135`, `:151-464`, `:466-476`, `:501-550`, `:552-599`, `:727-787`),
  checked against the clone with `tools/check-linux-blocks.py`. The functions left out
  (`sg_nents`, `sg_last`, `sg_init_one`, `sgl_alloc`, the `sg_miter` and copy functions,
  `extract_iter_to_sg`) are still declared by `scatterlist.h`. A call to one fails at
  link, which is `--no-undefined` (§7).
- **Appending to a table that has entries is refused** with `-EOPNOTSUPP`, in place of
  `:478-500`. Linux's merge onto the last entry finds that entry's last page from its frame
  number with `pfn_to_page`, and the layer has no descriptor for every frame. Linux
  refuses the same way where tables don't chain (`:475-476`). The ported code only builds
  fresh tables: `sg_alloc_table_from_pages_segment` (`drm_prime.c:865-867`) appends to an
  empty one.
- **A call with no pages is refused** with a warning and `-EINVAL`. Linux's loop still
  makes one entry from `pages[0]` (`:503-547`), past the array's end. No ported caller
  passes none, but the check costs nothing.
- **`-Wno-maybe-uninitialized`,** as Linux's GCC build (`scripts/Makefile.warn:168-170`).
  The port's build had missed it. GCC flagged `get_next_sg`'s `next_sg`, which is read only
  when `cur` is set, the same test that sets it (`:394-411`).
- **A page-sized part of a table is one of the layer's blocks** (`__get_free_page`,
  `:155-172`): one RenkuOS area per 127 entries. A table of single pages for a large buffer
  is then many areas (§11).

**Tests (host):** the harness gains areas with physical addresses, from a fake RAM with a
4 GiB line, and `vm_map_physical_memory_vecs`. They test:
- every order, its alignment, its zeroing, `GFP_DMA32`;
- refusals: a wrong order, a page not first, a page not the layer's, a block still mapped,
  interrupts off;
- `vmap` merging and its counts, and `vunmap` of other addresses;
- the mask rules, against Linux's numbers, and `dma_map_sgtable`'s unwinding: with DMA;
- threads.

*As built:* §9, `test_page`.

### 3.15 Time: clocks, `jiffies`, delays and sleeps (part 1 design)

The ported code reads `jiffies` 68 times in 37 files, and converts with
`msecs_to_jiffies` 59 times. It calls `udelay` 470 times in 148 files, `mdelay` 140,
`msleep` 170 in 104 files, `usleep_range` 28, `fsleep` 17 and `usleep_range_state` once
(`link_dp_training.c:275`). It reads the clocks through `ktime_get` 27 times,
`ktime_get_boottime_ns` 27, `ktime_get_ns` 11, `ktime_get_real_seconds` 4,
and `ktime_get_mono_fast_ns` 2 (`amdgpu_device.c:5400-5406`). It also calls `time64_to_tm`
once (`amdgpu_cper.c:47`). `ktime_get_ts64`'s one call is in code that `DEV_COREDUMP`, off,
leaves out (`amdgpu_dev_coredump.c:31-42`, `:634`).
These counts are from the imported files of the dev tree, 2026-12-06. No ported code takes
`jiffies`' address or assigns it; it only reads it.

Timers (`timer_setup`, `mod_timer`, `timer_delete_sync`) are used in three files: the
vblank-off timer (`drm_vblank.c:568`), the fence fallback (`amdgpu_fence.c:459`) and the ring
mux (`amdgpu_ring_mux.c:170`). DRM's software vblank uses an `hrtimer`
(`drm_vblank.c:2231-2278`), and `drm_syncobj.c` uses `schedule_timeout` (`:506`, `:1174`).
All of these need a thread of the layer's and waits with a timeout, so they are designed
with group 4 (below).

**What RenkuOS offers:**
- `system_time()` in microseconds and `system_time_nsecs()` in nanoseconds
  (`headers/os/kernel/OS.h:402-404`). On x86-64 each is one TSC read, scaled with a
  128-bit multiply (`src/system/libroot/os/arch/x86_64/system_time.cpp:18-55`, which the
  kernel builds too: `src/system/kernel/lib/arch/x86_64/Jamfile:17`). No lock, so they
  can be read anywhere, with interrupts disabled too.
- `real_time_clock_usecs()`: an offset plus `system_time()`
  (`src/system/kernel/real_time_clock.cpp:159-163`).
- `spin(microseconds)`: a busy wait on `system_time()` (`src/system/kernel/timer.cpp:443-450`).
  It has microsecond resolution, so `spin(0)` returns at once.
- `snooze` and `snooze_etc` (`OS.h:373-375`; `src/system/kernel/thread.cpp:3586-3608`)
  block the thread, and signals don't interrupt them in the kernel (`:3592-3597`). A KDEBUG
  kernel panics if they are called with interrupts disabled (`:1455-1460`).
- `add_timer` and `cancel_timer` (`headers/os/drivers/KernelExport.h:175-177`): hooks
  called in interrupt context. Group 4's question.

**The design:**
- **`HZ` is 1000,** as Linux's build (`CONFIG_HZ=1000`). Nothing ticks, so `HZ` only sets
  the unit of a jiffy. `generated/timeconst.h` is made as Linux's build makes it, by `bc`
  from `kernel/time/timeconst.bc` (`Kbuild:19-24`). Made here, it is byte for byte the
  Linux build's.
- **`jiffies` is computed when read,** from `system_time_nsecs()`:
  `INITIAL_JIFFIES + ns / (NSEC_PER_SEC / HZ)`. Linux's `jiffies` is a variable that the
  tick advances. Here no tick runs, and the value is right on every CPU, with interrupts
  disabled too, with no drift between `jiffies` and `ktime`. `INITIAL_JIFFIES` is Linux's,
  five minutes before the 32-bit wrap (`include/linux/jiffies.h:316`), so a 32-bit
  truncation bug shows early, as on Linux.
  - Linux's `jiffies.h` is taken unchanged. The layer's `linux/jiffies.h` includes it with
    `#include_next`, then defines `jiffies` as `((unsigned long)renku_jiffies())`. The cast
    makes a stray use of the name as a declarator or a member fail to compile, rather than
    declare a function.
  - `get_jiffies_64`, inline in `jiffies.h` before that define (`:95-98`), still names the
    variable. The layer defines none, so a call fails at link (`--no-undefined`, §7). The
    ported code makes none. Neither variable is defined, so no stale value can be read.
- **Conversions** are Linux's own lines, taken as marked blocks of `kernel/time/time.c`
  (GPL-2.0): `jiffies_to_msecs`, `jiffies_to_usecs`, `__msecs_to_jiffies`,
  `__usecs_to_jiffies`, `nsecs_to_jiffies64`, `nsecs_to_jiffies` and `ns_to_timespec64`
  (`:392-429`, `:535-606`, `:808-845`). They keep Linux's clamping to `MAX_JIFFY_OFFSET`
  (`jiffies.h:330`). `time64_to_tm` comes from `kernel/time/timeconv.c` (LGPL-2.0+).
- **Clocks:** `ktime.h`, `timekeeping.h` and the time headers are taken unchanged. The
  layer defines the external functions the code calls:
  - `ktime_get` and `ktime_get_mono_fast_ns` are `system_time_nsecs()`;
  - `ktime_get_with_offset`: boot time is the monotonic clock, real time is
    `real_time_clock_usecs()`, and TAI is real time, as Linux's is until something sets
    the TAI offset (`kernel/time/timekeeping.c:265`, `:1840-1842`);
  - `ktime_get_real_seconds`.

  Any other function of `timekeeping.h` fails at link.

  *Not read:* whether RenkuOS suspends, which would make boot time and monotonic time
  differ. They are the same here.
- **Busy waits:** `linux/delay.h`, `asm-generic/delay.h` and x86's `asm/delay.h` are taken
  unchanged. So `udelay` and `ndelay` of a constant of 20,000 or more fail at link, as in
  Linux (`asm-generic/delay.h`, `__bad_udelay`). The layer defines `__udelay`, `__ndelay`
  and `__const_udelay` over a new bridge call, `renku_spin_ns`. It busy-waits on
  `system_time_nsecs()`, as `spin` does on `system_time()`, so `ndelay(100)` waits 100 ns
  rather than nothing. `__const_udelay` gets its argument in units of 2⁻³² s and rounds
  the wait up, so it is never shorter than asked. The layer doesn't define `__delay` or
  `loops_per_jiffy`, which the ported code doesn't use. They fail at link if it does.
- **Sleeps:** the layer defines `msleep` and `usleep_range_state`:
  - `msleep(ms)` calls `snooze` for `ms` milliseconds and `usleep_range_state` for `min`.
    Each sleeps at least the time asked, as Linux's do (`kernel/time/sleep_timeout.c:313-319`,
    `:362-376`).
  - `msleep(0)` returns at once, as Linux's does.
  - Both states the code passes, `TASK_UNINTERRUPTIBLE` and `TASK_IDLE`, are
    uninterruptible, as `snooze` is.
  - `usleep_range_state` keeps Linux's warning when `max < min` (`:367-368`).
  - `fsleep`, `usleep_range` and `ssleep` are `delay.h`'s inlines.
- **A sleep with interrupts disabled** is a bug in the caller. The layer's spinlocks
  disable interrupts (`layer/src/renku/lock.cpp:81-85`), so this check catches a sleep
  under a spinlock too. Linux would schedule while atomic, and a KDEBUG RenkuOS kernel
  panics. The layer warns once, then busy-waits for the same time. The machine stays up,
  and the warning names the caller.
- **`sched.h` starts here.** `delay.h` reads only the task states from it. The layer's
  `linux/sched.h` (group 4) begins with those, Linux's values (`include/linux/sched.h:107-141`,
  marked).
- **Timers, hrtimers and `schedule_timeout`: with group 4.** The plan for them, to be
  checked then:
  - a layer thread runs the callbacks, with interrupts enabled and sleeping refused, as
    Linux's timer softirq does;
  - the thread waits until the earliest expiry;
  - `mod_timer` wakes it if the new expiry is earlier;
  - pending timers stay on `timer->entry`, so Linux's inline `timer_pending` is right;
  - `timer_delete_sync` waits for a running callback.

  The interrupt-context hooks of `add_timer` are not used. A callback there would run with
  interrupts disabled, and a callback that ends with `spin_unlock_irq` would re-enable them
  inside RenkuOS's interrupt handler. `lib/ratelimit.c` waits too: its header prints
  `current->comm` (`include/linux/ratelimit.h:61`).

**What a hostile program could do:** none of these functions takes a program's value
directly. Program timeouts reach `nsecs_to_jiffies` (`amdgpu_gem.c:662`) and group 4's
waits through Linux's own conversions, which clamp. A program can make only its own thread
sleep. Busy-wait lengths come from the driver, or from the VBIOS (`atom.c`'s delay opcode),
as on Linux.

**Tests (host):**
- `jiffies` against the harness's clock, from `INITIAL_JIFFIES`, across the 32-bit wrap;
- the conversions, at Linux's limits;
- `ktime` against the harness's clock;
- each busy wait at least as long as asked, and not far longer;
- `msleep` and `usleep_range_state` asking the harness to sleep for the right time;
- a sleep with interrupts disabled: one warning, then a busy wait.

**As built** (2026-12-06):
- `layer/include/linux/jiffies.h` (the wrapper), `asm/timex.h` (empty) and `sched.h` (the
  task states, `sched.h:106-141`, marked). Linux's `jiffies.h`, `ktime.h`,
  `timekeeping.h`, `delay.h`, `asm-generic/delay.h`, x86's `asm/delay.h`, `time.h`,
  `time32.h`, `timex.h` and their small vdso and uapi headers are taken unchanged.
- `tools/gen-timeconst.sh` makes `generated/timeconst.h` from the `HZ` row. Run by
  `tools/reimport.sh`, it gives a file identical to the Linux build's.
- `layer/src/linux/clock.c` (the layer's own), `time.c` (blocks `:385-430`, `:529-606`,
  `:793-845` of `kernel/time/time.c`) and `timeconv.c` (`:35-141` of
  `kernel/time/timeconv.c`). `tools/check-linux-blocks.py` finds every block identical.
  The RenkuOS side is `layer/src/renku/time.cpp`, which passed the host syntax check only.
- **Each sleep function warns once on its own:** a single `WARN_ONCE` in a shared helper
  would warn only for the first caller with interrupts disabled. So it is a macro, one
  site per caller.
- **`__const_udelay` rounds up with a shift and a remainder test,** not `DIV_ROUND_UP_ULL`,
  whose addition could wrap near `U64_MAX`. Products past `u64`, in `__udelay` too, wait
  as long as `u64` allows.
- A sleep past RenkuOS's clock range is cut to it (`S64_MAX` ns), not passed on negative.

### 3.16 Threads and waiting (part 1 design)

Group 4 is designed in parts, each before its code:
1. task identity: `current`, pids, the program (below);
2. waits: wait queues, completions, `schedule_timeout`, signals;
3. the layer's threads: workqueues, kthreads, timers and hrtimers, as one design, built in
   two steps: kthreads and timers, then (after RCU) workqueues and hrtimers (§3.16.3);
4. RCU;
5. rw semaphores, `rwlock_t`, seqlocks and rate limits (§3.16.5).

#### 3.16.1 Task identity: `current`, pids and the program

**What the ported code asks of a task** (the imported files, 2026-12-06):
- **A task for each thread, to wait and be woken.** `drm_syncobj.c` keeps `current` in its
  wait entry (`:486`, `:1081`), sets its state (`:491`, `:1136`) and sleeps in
  `schedule_timeout` (`:506`, `:1174`). A fence callback then wakes that task
  (`:1010`, `:1031`). Two threads of one program can wait at the same time.
- **One pid object per program, compared by pointer:**
  - `drm_file.c:145` keeps `get_pid(task_tgid(current))` in the open file.
  - `drm_file_update_pid` moves it to the program now using the file (`:452-482`, called
    from `drm_ioctl.c:808`).
  - `drm_master_check_perm` lets a program set or drop DRM master only if that pointer is
    `task_tgid(current)` (`drm_auth.c:232-242`). `capable()` is false for every program
    (§3.2), so the pointer is the whole check.
  - `pid_task(pid, PIDTYPE_TGID)` names the program in `drm_file_err`, or "Unset" once it
    has gone (`drm_file.c:1030-1035`).
- **The program's task, kept in a buffer:**
  - The userptr ioctl reaches `amdgpu_ttm_tt_set_userptr` with `USERPTR` off too
    (`amdgpu_gem.c:563`). That function keeps `get_task_struct(current->group_leader)` in
    the buffer (`amdgpu_ttm.c:1355-1358`), and `->mm` is read through it later (`:1376`).
  - `usermm != current->mm` then refuses another program's userptr buffer
    (`amdgpu_gem.c:243`, `amdgpu_cs.c:955`, `amdgpu_bo_list.c:99`).
- **The program, in the scheduler:** `current->group_leader` (`sched_entity.c:134`,
  `:377-379`, `:643`). `PF_EXITING` and `exit_code` are read only in
  `drm_sched_entity_flush` (`:365-379`).
- **Names and numbers, for logs:**
  - `current->comm` (`drm_ioctl.c:883`, `:922`, `:930`; `drm_file.c:243`, `:333`;
    `drm_framebuffer.c:886`), and the fence timeline names (`amdgpu_eviction_fence.c:134`,
    `amdgpu_userq_fence.c:88`);
  - `task_pid_nr` and `task_pid_vnr` (`drm_ioctl.c:199`);
  - `current->pid`, `->tgid` and `group_leader->comm` (`amdgpu_vm.c:2572-2579`), and the
    VRAM manager's owner (`amdgpu_vram_mgr.c:567-568`).

  One behaviour reads a name: atomic modesetting is refused to a program whose name starts
  with `X` (`drm_ioctl.c:342`).
- **Not reached in this build:**
  - RAS compares pid and name only in a debugfs write (`amdgpu_ras.c:266-267`, from `:559`,
    `:584`). `DEBUG_FS` is off.
  - `mmput` is under `USERPTR` (`amdgpu_ttm.c:744`, `:793`) and under `LOCKDEP`
    (`dma-resv.c:774`, `:813`), both off.
  - `pid_nr` is under `DEBUG_FS` (`amdgpu_gem.c:1341`, `:1368`).

  No ported C file takes `get_task_struct(current)`, calls `thread_group_leader`, or tests
  `PF_KTHREAD`.

**Linux's task** (`linux-7.3`):
- **The fields read above are a few of `struct task_struct`** (`include/linux/sched.h:835`):
  - `__state` (`:843`), `usage` (`:855`), `flags` (`:857`);
  - `mm` (`:980`) and `exit_code` (`:986`);
  - `pid` and `tgid` (`:1080-1081`) and `group_leader` (`:1104`);
  - `comm[TASK_COMM_LEN]` (`:1190`), with `TASK_COMM_LEN` 16 (`:325`).

  The rest of the struct is the scheduler's, and credentials, signals and namespaces.
- **`comm` is the executable's name,** set at exec (`:1184-1189`). Readers copy it without
  a lock, and writers pad it, so a reader always gets a terminated string (`:2035-2057`).
- **`task_tgid` reads `task->signal->pids[PIDTYPE_TGID]`** (`sched/signal.h:677-680`).
  - `struct pid` holds a count, pidfs state and namespace numbers (`pid.h:58-74`).
  - `get_pid` counts (`:87-92`).
  - `pid_task` gives the task still attached to the pid, or `NULL` (`kernel/pid.c:466-478`).
- **`get_task_struct` and `put_task_struct` count `usage`** (`sched/task.h:115-119`,
  `:129-131`).
- **A kernel thread is its own thread group.**
  - `kthreadd` makes it without `CLONE_THREAD` (`kernel/kthread.c:459-460`).
  - Fork marks it `PF_KTHREAD` (`kernel/fork.c:2153-2155`).
  - A task cloned from a kernel thread has no `mm` (`:1579-1589`).

**What RenkuOS offers** (`renkuos-source`):
- **A team is a program, and its id is its main thread's id** (`src/system/kernel/team.cpp:1764-1770`
  for a new program, `:2235` for fork). A Linux process's tgid is likewise its leader's pid.
- **The current thread and team:** `thread_get_current_thread()`
  (`headers/private/kernel/thread.h:102-109`), and `team_get_current_team_id` and
  `team_get_kernel_team_id` (`team.h:31-33`).
- **Names:**
  - `get_thread_info` copies a thread's name under the thread's lock
    (`thread.cpp:3404-3424`, `:3355`).
  - `get_team_info` copies the team's name under the team's lock (`team.cpp:2806`,
    `:2822`; `headers/os/kernel/OS.h:259`).
  - A program may rename only its own team's threads (`thread.cpp:3532-3534`).
  - Exec renames the team and its main thread (`team.cpp:2085`, `:2094`).
- **Ids are reused.**
  - Thread ids wrap, skipping only ids in use (`thread.cpp:2576-2591`).
  - The `serial_number` fields are set to -1 and never assigned (`team.cpp:439`,
    `thread.cpp:267`), so they can't tell two objects apart.
- **Three ways to learn that a team has gone:**
  - **The "teams" notification service** (`team.cpp:98-103`, `:409-426`). A notice names
    the event, the team id and the `Team` object itself (`"teamStruct"`, `:423`).
    - `TEAM_REMOVED` is sent from `team_delete_team` once all the team's threads have gone
      and the team is unlocked (`:3449`, `:3492-3494`).
    - `TEAM_EXEC` is sent at exec, after the team is renamed (`:2085`, `:2105`).
    - A listener is added with `NotificationManager::AddListener("teams", mask, listener)`,
      as the system profiler does (`debug/system_profiler.cpp:418-420`).
    - The service holds its recursive lock while it calls listeners
      (`events/Notifications.cpp:257-261`, `:174-190`). `RemoveListener` takes the same
      lock (`:233-236`). So when `RemoveListener` returns, no listener call is running, and
      none will come.
  - **Team watchers:** `start_watching_team` adds a hook that `team_delete_team` calls with
    the team locked (`team.cpp:3666-3692`, `:3455`, `:3468-3476`). `stop_watching_team` finds
    the team by id (`:3696-3703`). Once a dying team has left the team table, it can't be
    found, while its hook may still be about to run.
  - **Data tied to a team:**
    - `team_associate_data` adds an object to the current team (`team.cpp:3900-3904`,
      `team.h:66`).
    - `Team::~Team` calls each object's `OwnerDeleted`, before it frees anything
      (`:524-526`), and then drops its reference, which may delete the object
      (`:3845-3848`).
    - `team_dissociate_data` acts only on the current team (`:3875-3878`).
- **A thread doesn't end inside the kernel.** A deadly signal is acted on only on the way
  back to user space (`thread.cpp:2489-2503`, `signal.cpp:924-931`). So a thread that is
  inside the layer leaves it before it can end.
- **Exec keeps the team, its id and its `VMAddressSpace`.** It deletes the areas
  (`team.cpp:2057`) and then notifies `TEAM_EXEC` (`:2105`).
- **`THREAD_REMOVED` is sent from the ending thread** (`thread.cpp:2392`) through the
  kernel's private notification manager. The design doesn't use it (below). Its
  two-argument `Notify` passes the thread id as the team and the team id as the thread
  (`:142-145`, against `:127`). Listed in §11, to raise with RenkuOS.

**The design:**
- **Each thread gets a task when it enters the layer.**
  - **The entry points** are where RenkuOS calls the layer and the layer runs Linux code:
    - the device hooks (open, close, free, control);
    - `init_driver` and `uninit_driver` (§4.1);
    - the layer's own threads (part 3).

    Each calls one helper, `renku_enter()`, before Linux code runs, and `renku_leave()`
    after it.
  - **On a thread's first entry** the helper makes its task with the layer's `kmalloc`
    (§3.13). This is process context. If it fails, the hook returns `B_NO_MEMORY` before
    any Linux code runs. Not an object cache, as RenkuOS keeps its own `Thread` objects
    (`thread.cpp:2873`): `object_cache_free` stores into a depot under its `rw_lock`, which
    sleeps (`src/system/kernel/slab/Slab.cpp:1401-1404`, `slab/ObjectDepot.cpp:311-314`,
    `slab/ObjectDepot.h:19`).
    A task's last reference may be dropped with interrupts disabled, and the layer's
    `kfree` handles that (§3.13). Nested entries are
    counted, and the last leave takes the task out of the map and drops the map's reference.
  - **`current` looks the thread up** in a map from thread id to task. The map is a hash
    table of fixed buckets whose links are in the tasks themselves, so adding a task never
    allocates. It is split into 16 shards, each under one of the layer's spinlocks, which
    disable interrupts (§3.7), as the layer's block table is (§3.13). So `current` never
    allocates and never fails, and it works with interrupts disabled.
  - **A thread id can't be reused while it is in the map.** Its thread is inside the
    layer, so it is alive (above).
  - **A task is freed at its last reference.** A `get_task_struct` keeps the task after its
    thread has left the layer.
  - **Rejected:**
    - one task per program: two waiting threads would share one `__state`, and a wake
      could reach the other thread;
    - making the task at the first `current` and freeing it on `THREAD_REMOVED`: `current`
      would allocate where it can't fail, perhaps with interrupts disabled. It would also
      depend on a private API, and a missed notice would leak the task.
- **Each program has one leader task, its `group_leader`.**
  - **It holds** the program's `struct pid` (the tgid), its name and its `mm`, and it is
    reference-counted. Each thread's task holds a reference on its leader.
  - **It is made at the program's first entry.** It is kept in a second map of the same
    kind, keyed by the `Team` object.
  - **The layer learns that a program has gone from the "teams" service.** Its listener
    is added when the driver loads, before any entry, and removed when it unloads.
    - On `TEAM_REMOVED` the listener finds the leader by the notice's `Team` object, takes
      it out of the map, marks it gone, and drops the map's reference.
    - On `TEAM_EXEC` it copies the team's new name into the leader.
    - The listener runs in process context, so it may take the layer's locks and free.
  - **It is keyed by the object, not the team id.** The key leaves the map at
    `TEAM_REMOVED`, while the object still exists. So a new team, with a reused id or at
    the same address, never finds an old leader.
  - **Rejected:**
    - `team_associate_data`: the layer can't undo it for another team when the driver
      unloads, so a team that outlives the driver would later call `OwnerDeleted`, and
      delete the object, in code that is gone (above).
    - Team watchers: when the driver unloads, a dying team's hook may still be about to
      run in code that is gone (above).

    The "teams" listener has neither problem, because `RemoveListener` waits for any call
    in progress.
  - **The layer's own `linux/pid.h`:**
    - `task_tgid(t)` is the leader's `struct pid`;
    - `get_pid` and `put_pid` count references on the leader;
    - `pid_task(pid, PIDTYPE_TGID)` gives the leader while its team lives, and `NULL` once
      `TEAM_REMOVED` has been seen. As on Linux, that is once all its threads have gone.
  - **The leader is not a thread.** Nothing waits on it, and its `__state` is never set.
    On Linux the main thread is its own leader. Here the main thread's task and the leader
    are two objects with the same pid, since a team's id is its main thread's id. The
    ported code never compares `current` with its `group_leader` (above).
  - **`mm` is a `struct mm_struct` inside the leader.** In M1 and M2 it is only an
    identity: one per program, and never reused while anything refers to it, because it
    lives as long as the leader. What exec does to it is designed in M3, with userptr:
    - Linux's `comm` changes at exec (`sched.h:1184-1189`).
    - Whether Linux's exec keeps or replaces `mm`, and keeps the tgid, is in
      `fs/exec.c`, outside the sparse clone: *not read.*
    - RenkuOS keeps the team (above).
- **Kernel threads are each their own group, as on Linux.**
  - A thread of the kernel team (`team_get_kernel_team_id`) gets a task that is its own
    leader, with `PF_KTHREAD` and no `mm`, as Linux's kernel threads (above).
  - RenkuOS's kernel team is not a program: it has no user memory, and nothing in the
    ported code needs kernel threads grouped.
  - So a DRM file that the driver opens for itself (fbdev emulation, M2) keeps its thread's
    own pid.
  - No notice tells the layer when a kernel thread outside the layer ends. So its leader is
    marked gone when the thread leaves the layer for the last time. The layer's own threads
    stay inside the layer for their whole life (part 3).
- **The fields:**
  - `pid` is the RenkuOS thread id. `tgid` is the team id, or for a kernel thread its own
    id.
  - **`comm`** is the thread's name for a thread's task and the team's name for a leader.
    - It is copied through `get_thread_info` and `get_team_info`: a thread's name when its
      task is made, a team's when its leader is made and again on `TEAM_EXEC`, since exec
      renames the team (above).
    - It is cut to 15 characters and padded, as Linux's writer does. Copying with padding
      keeps readers safe without a lock, by Linux's own rule (`sched.h:2041-2051`).
    - **Departure from Linux:** control bytes (below 0x20, and 0x7f) become `?`. A program
      chooses its threads' names and its executable's name, and names reach the syslog
      through `printk`, where a newline could make a false log line. Only the log text
      changes. The `X` test reads the first byte, which changes only if it was a control
      byte.
  - **`flags`:**
    - `PF_KTHREAD` is set for kernel threads.
    - `PF_EXITING` is never set. On RenkuOS the files of a dead team are closed in whichever
      thread drops the last reference to its I/O context (`team.cpp:530-531`), not in the
      dying thread. So `drm_sched_entity_flush` asks about the file's own team instead
      (group 6).
    - `exit_code` is 0.
  - `usage` is a `refcount_t`. `__state` belongs to waits (part 2).
- **Linux code reached outside an entry is a bug of the layer.** `current` then gives a
  static kernel task (pid 0, `PF_KTHREAD`, no `mm`) and warns once, naming the caller.
- **The interrupt handler** (§4.3) gets a per-CPU static task instead, with no warning.
  Linux code in a hard interrupt doesn't own the task it interrupted. The handler marks
  its CPU while it runs.

**What a hostile program could do:**
- **Choose names.** A program can set its own team's name (its executable's name) and its
  own threads' names; renaming another team's thread is refused (`thread.cpp:3532-3534`).
  Names reach only logs, fence timeline names, and the `X` test, which affects only the
  program's own file. Control bytes are replaced.
- **Take another program's identity: it can't.** Pids and leaders come from RenkuOS's own
  ids and objects, never from a program's values. A leader is found through the current
  `Team` object, and it leaves the map before that object is freed. So the master check
  and the userptr `mm` check compare identities that can't be forged, or reused while
  anything refers to them.
- **Use memory.**
  - Each thread inside the layer has one task. RenkuOS limits threads, to 4,096 by default
    (`thread.cpp:85`).
  - Each team that has entered has one leader.
  - DRM files and buffers keep references, which are freed with them.
- **Pass a DRM file to another program.** As on Linux, `drm_file_update_pid` moves the
  file's pid to the program now using it, unless the file was master (`drm_file.c:452-482`).

**Tests (host):**
- `current` for each harness thread; nested entries; the task freed at the last leave, and
  kept by a reference taken before it;
- two threads of one team: one leader and one pid object, two tasks;
- two teams: two pid objects;
- a team gone: `pid_task` gives `NULL`, and references held stay valid. A new team at the
  same address gets a new leader;
- a kernel thread: its own leader, `PF_KTHREAD`, no `mm`;
- `comm`: cut at 15, control bytes replaced, a leader's name copied again on `TEAM_EXEC`;
- `TEAM_REMOVED` for a team never seen, and for one seen: only the second marks a leader gone;
- unloading with leaders left: each is dropped, and the leak reported;
- outside an entry: the static task, and one warning;
- the task can't be made: the entry returns `B_NO_MEMORY`, and no Linux code runs;
- planted bugs (`tests/host/mutations.tsv`).

**As built** (2026-12-06):
- **Headers:**
  - the layer's `linux/sched.h` gains the task, Linux's `TASK_COMM_LEN`
    (`sched.h:320-326`), its `PF_` flags (`:1796-1829`) and `get_task_comm`
    (`:2053-2057`), each marked;
  - new: `asm/current.h` (`current` is `get_current()`, a function), `linux/pid.h`,
    `linux/sched/task.h` (Linux's `get_task_struct`, `task.h:115-119`, marked) and
    `linux/sched/signal.h` (`task_tgid` only);
  - `linux/mm_types.h` gains `struct mm_struct`, an identity only;
  - `linux/pid_types.h`, an enum and two declarations, is taken unchanged.
- **`layer/src/linux/task.c`** (MIT) holds the maps, the entries, `get_current`, the task's
  references, the pid functions, the interrupt marks and the team notices.
  `renku_enter` returns 0 or `-ENOMEM`; the hook turns that into `B_NO_MEMORY`.
  `renku_enter` with interrupts disabled warns and returns `-EINVAL`.
- **The RenkuOS side, `layer/src/renku/task.cpp`:**
  - `renku_identity` reads the thread and team through `get_thread_info` and
    `get_team_info`.
  - The "teams" listener is made with placement new, as the kernel makes its own services
    (`thread.cpp:2921`), so the add-on's static constructors are not relied on.

  It passed the host syntax check only.
- **The leader's name on exec** is read with `get_team_info` from the notice's team id. The
  team lock is not held when `TEAM_EXEC` is sent (`team.cpp:2084-2086`, `:2105`).
- **`get_task_comm` is not tested.** It is Linux's macro over `strscpy_pad`, and the string
  functions (`lib/string.c`) are not designed yet.
- **The harness:**
  - It stands in for `renku_identity` and the listener. Notices are delivered under one
    lock, as the service's are.
  - It can give a thread another id, so that two ids share a bucket.
  - Its calls to the Linux side's notice functions are weak, so tests without `task.c`
    still link.

#### 3.16.2 Waits: wait queues, completions, `schedule_timeout`, signals and preemption

**What the ported code asks** (the imported files, 2026-12-06; calls, not mentions):
- **Wait queues:** `init_waitqueue_head` 11; `wait_event` 3, `_timeout` 4, `_interruptible`
  4, `_interruptible_timeout` 5, `_killable` 1, `_lock_irq` 2, `_interruptible_locked` 1;
  `wake_up` 6, `wake_up_all` 9, `wake_up_all_locked` 1, `wake_up_interruptible` 7,
  `wake_up_interruptible_poll` 2. None calls `add_wait_queue`, `prepare_to_wait` or
  `DEFINE_WAIT` itself: the macros do.
- **Completions:** `init_completion` 9, `reinit_completion` 6, `complete` and
  `complete_all` (12), `try_wait_for_completion` 6, and `wait_for_completion` in its plain,
  `_timeout`, `_interruptible`, `_interruptible_timeout` and `_killable` forms (19).
- **A task waited on by hand:** `drm_syncobj.c` stores `current` in a wait entry (`:486`),
  loops on `set_current_state(TASK_INTERRUPTIBLE)`, `signal_pending(current)` and
  `schedule_timeout` (`:490-507`), and is woken by `wake_up_process(wait->task)` from a
  fence callback (`:1010`) or under the syncobj's lock (`:1031`). A fence callback can run
  in the interrupt handler, where amdgpu signals its fences.
- **`-ERESTARTSYS`** comes back from interruptible waits, and amdgpu, TTM and DRM compare
  against it (for example `amdgpu_cs.c:1216`, `ttm_bo.c:387`, `drm_vblank.c:1857`). It is
  Linux's 512 (`include/linux/errno.h:14`), never a RenkuOS code.
- **Preemption:** `preempt_disable`/`preempt_enable` around the GPU clock reads
  (`smuio_v15_0_8.c:52-59`, `gfx_v9_0.c:4339-4350`, `gfx_v10_0.c:7730-7788`,
  `gfx_v11_0.c:5319-5341`), the scheduler queue's push (`include/drm/spsc_queue.h:71-85`)
  and DC's floating point (`amdgpu_dm/dc_fpu.c:98`, `:130`).
- **Context tests:** `in_interrupt` 6 (`drm_cache.c:306`, `:344`; `amdgpu_gfx.c:1267`,
  `:1339`, `:1439`; `amdgpu_gmc.c:899`), `in_task` 2 (`amdgpu_device.c:918`,
  `dc_fpu.c:97`), `in_atomic` and `irqs_disabled` once (`include/drm/drm_util.h:64`).
- `cond_resched` 3, `yield` 1 (`i2c-algo-bit.c:333`), `might_sleep` 8.

**Linux's rules** (`linux-7.3`):
- **Everything reduces to four operations.** `wait.h`'s macros loop on
  `prepare_to_wait_event`, the condition, and `schedule` or `schedule_timeout`, then
  `finish_wait` (`___wait_event`, `include/linux/wait.h:302-327`; `kernel/sched/wait.c:290-316`,
  `:376-399`). Completions do the same over simple wait queues
  (`kernel/sched/completion.c:85-110`; `kernel/sched/swait.c`). A wake calls the entry's
  function, by default `try_to_wake_up(entry->private, mode, flags)`
  (`kernel/sched/core.c:7614-7619`). So the layer has to supply only:
  - **the state store:** `set_current_state` is `smp_store_mb(current->__state, state)`
    (`include/linux/sched.h:247-251`);
  - **`try_to_wake_up(p, state)`:** "if (`@state` & `@p->state`) `@p->state` = TASK_RUNNING",
    and make `p` runnable; it returns whether it did (`core.c:4238-4274`). It issues a full
    barrier before reading the state, pairing with `set_current_state` (`sched.h:203-238`);
  - **`schedule`:** a task still `TASK_RUNNING` doesn't sleep. One with a signal pending that
    its state allows is set running and doesn't sleep either (`try_to_block_task`,
    `core.c:6748-6762`, checked under the run-queue lock, `:7142-7155`);
  - **`signal_pending`:** an unblocked signal waits for the task (`sched/signal.h:387-397`),
    and `signal_pending_state` applies it to a state: `TASK_INTERRUPTIBLE` for any signal,
    `TASK_WAKEKILL` for `SIGKILL` only (`:409-417`).
- **A wake can be missed only by not looking.** The waiter stores its state, then checks its
  condition; the waker sets the condition, then reads the state. One of the two sees the
  other (`sched.h:203-238`). A wake that comes early leaves the task running, so its
  `schedule` returns at once. Every caller loops and checks its condition again, so an early
  or spurious return is allowed (`sched.h:232-236`).
- **`wake_up_interruptible` wakes only `TASK_INTERRUPTIBLE` sleepers** (its mode is
  `TASK_INTERRUPTIBLE`, `wait.h:228`), while `wake_up` and `wake_up_process` wake both
  (`TASK_NORMAL`, `wait.h:221`, `core.c:4568-4571`).
- **`schedule_timeout(t)`** (`kernel/time/sleep_timeout.c:61-108`):
  - `MAX_SCHEDULE_TIMEOUT` (`LONG_MAX`, `sched.h:330`) sleeps with no limit and returns it;
  - a negative `t` logs "wrong timeout value", sets the task running and returns 0;
  - otherwise it sleeps until `expire = t + jiffies` or a wake, and returns
    `expire - jiffies`, never below 0. A timer wakes the task with `wake_up_process`, so the
    task is always running on return.
- **`io_schedule_timeout` is `schedule_timeout` with I/O-wait accounting** (`core.c:8184-8212`).
  `yield` sets the task running and gives up the CPU (`kernel/sched/syscalls.c:1388-1392`).
- **`preempt_disable`** keeps the thread on its CPU and unpreempted until `preempt_enable`.
  Hardware interrupts still come. Sleeping inside is a bug.
  - DC's floating point counts its depth per CPU (`dc_fpu.c:99`, `this_cpu_inc_return`). If
    another thread could run on the CPU in between, it would see depth 2, skip its own
    `kernel_fpu_begin`, and compute with the program's MXCSR (M0 §7).
  - The scheduler queue's consumer waits for the producer's store between its `xchg` and
    `WRITE_ONCE` (`spsc_queue.h:76-77`), spinning (`:114`). A producer preempted there
    leaves it spinning.

  So `preempt_disable` must really stop preemption, not only migration.
- **`in_interrupt()`** is true in hard and soft interrupts. **`in_task()`** is its opposite,
  NMIs aside. **`in_atomic()`** is a non-zero preemption count, which a spinlock held also
  makes.

**What RenkuOS offers** (`renkuos-source` c661e7e8):
- **`ConditionVariable`** (`headers/private/kernel/condition_variable.h:25-101`;
  `src/system/kernel/condition_variable.cpp`):
  - An entry added before the wait catches a notify that comes in between: `Wait` then
    returns at once (`:187-191`). The layer's `ww_mutex` already relies on that (§3.7).
  - `NotifyAll` takes only spinlocks with interrupts disabled (`:364-377`), so it may be
    called from an interrupt handler. A handler doesn't switch threads in the middle: the
    switch waits for its end (`scheduler.cpp:503-510`).
  - `Wait` takes `B_CAN_INTERRUPT` (any unblocked signal) or `B_KILL_CAN_INTERRUPT`
    (`SIGKILL` and `SIGKILLTHR`, `ksignal.h:33-34`), and `B_RELATIVE_TIMEOUT`, in µs
    (`:179-203`; `thread.cpp:3105-3140`).
  - The signal check is made under the scheduler lock before the thread blocks
    (`thread_block_locked`, `thread.cpp:3051-3061`; `thread_is_interrupted`,
    `thread.h:194-201`). A signal sent later interrupts the wait (`signal.cpp:1555-1562`; kills,
    `:1492-1496`).
    So no signal is missed between the check and the sleep.
  - `Wait` panics with interrupts disabled on a KDEBUG kernel (`:167-172`).
- **RenkuOS's own compatibility layer builds its sleeps this way.** FreeBSD's `msleep`,
  `wakeup` and `cv_*` are `ConditionVariable` and `ConditionVariableEntry`
  (`src/libs/compat/freebsd_network/synch.cpp:17-41`, `condvar.cpp:19-66`). The C struct
  holds the object as sized storage, checked with `static_assert` (`condvar.cpp:15`,
  `compat/sys/condvar.h:16-22`). The layer's bridge already does the same (§3.7).
- **The thread blocking API, `thread_prepare_to_block` and `thread_block`, is not usable
  for `set_current_state`.** "In between these two steps no functionality that uses the
  thread blocking API for this thread shall be used" (`thread.h:240-242`). Linux code may
  lock a mutex between `set_current_state` and `schedule`, so the RenkuOS block may begin
  only inside the layer's `schedule`.
- **Signals:**
  - A program's thread gets signals pending in its own set or its team's
    (`Thread::AllPendingSignals`, `thread_types.h:790-793`).
  - A kernel thread never has one pending: a signal only wakes it (`signal.cpp:1461-1465`).
  - An ignored signal is still added to the pending set until the thread leaves the kernel
    (`:1467-1470`), so an interruptible wait can end early for it. RenkuOS's own
    interruptible waits end the same way.
- **An interrupted ioctl is restarted, as Linux restarts `-ERESTARTSYS`.** `_user_ioctl`
  returns through `SyscallRestartWrapper` (`src/system/kernel/fs/fd.cpp:1004-1006`), which marks
  `B_INTERRUPTED` for restart (`headers/private/kernel/syscall_restart.h:80-90`). The restart
  is kept when no handler runs (`signal.cpp:1317-1328`) or the handler has `SA_RESTART`
  (`:1265-1268`); otherwise the program sees `EINTR`, which is `B_INTERRUPTED`
  (`headers/os/support/Errors.h:203`). libdrm retries on `EINTR` (`libdrm-2.4.134/xf86drm.c:695-697`).
- **Preemption, per thread:** `Thread::preemption_disabled`
  (`headers/private/kernel/thread_types.h:430-433`, commit `75322b3c`, an ancestor of the
  pin; the test machine runs the pin's commit, M0-shared-core.md:75, :788). While it is above 0, the scheduler doesn't
  preempt the thread, and a reschedule asked for meanwhile stays pending
  (`scheduler/scheduler.cpp:517-521`). A thread that blocks anyway is switched out, and the
  scheduler logs it (`:522-530`). RenkuOS's NVMM driver uses it like this: it counts up,
  then a full barrier, and on the way down a full barrier, then
  `scheduler_reschedule_if_necessary` at 0 (`src/add-ons/kernel/drivers/nvmm/nvmm_haiku.cpp:196-226`).
  That function does nothing with interrupts disabled (`kscheduler.h:123-141`).
- `thread_yield` (`thread.h:89`).

**The design:**
- **Linux's wait code, unchanged.** `wait.h`, `swait.h` and `completion.h` are taken whole.
  `kernel/sched/wait.c`, `swait.c` and `completion.c` come in as marked blocks, like
  `scatterlist.c` (§3.14). Their licences are GPL-2.0-only (`wait.c`) and GPL-2.0, as for the blocks taken
  before. A function
  that needs something not designed yet is left out: `wait_woken` (kthreads, part 3; part 3
  then found no ported caller, §3.16.3),
  `woken_wake_bit_function` (`wait_bit.h`) and `__wake_up_pollfree` (poll). A later caller
  fails to link; it doesn't get a stand-in.
- **Each task gets a wait lock and a condition variable** (the bridge's storage, checked
  against the real types as in §3.7). The layer writes the four operations:
  - **`try_to_wake_up(p, state, flags)`:** under `p`'s wait lock, if `p->__state & state`,
    set `TASK_RUNNING` and notify `p`'s variable. Returns whether it did. The flags are
    placement hints (`WF_SYNC`, `WF_CURRENT_CPU`) and are ignored. Linux's
    `default_wake_function` check stays. Any context, the interrupt handler too.
    `wake_up_process` and `wake_up_state` are Linux's one-line callers.
  - **`schedule_timeout(t)`**, and `schedule` as `schedule_timeout(MAX_SCHEDULE_TIMEOUT)`:
    1. Linux's limits first: `MAX_SCHEDULE_TIMEOUT`, and the negative-value message
       (`sleep_timeout.c:66-91`).
    2. Under the wait lock: if the task is running, don't sleep. Else, if
       `signal_pending_state` holds, set it running and don't sleep. Else, add an entry
       to the task's variable.
    3. Drop the lock and wait: `B_CAN_INTERRUPT` for `TASK_INTERRUPTIBLE`,
       `B_KILL_CAN_INTERRUPT` for `TASK_WAKEKILL`, neither otherwise. The timeout is
       `t` jiffies in µs, or none for `MAX_SCHEDULE_TIMEOUT`, or none when `t` × 1000 µs
       would pass `INT64_MAX`.
    4. Set the task running. Return `expire - jiffies`, never below 0, Linux's arithmetic
       (`:93`, `:106-108`).

    A wake before step 2 is seen there; one after it ends the wait. A signal before the
    wait is seen by step 2 or by RenkuOS's own check before blocking. The entry is the
    thread's own, and nothing else notifies the variable. A mutex taken between
    `set_current_state` and `schedule` waits on its own RenkuOS object, so it can't take the
    task's wake: if the wake comes then, the task is left running, and `schedule` returns.
  - **`signal_pending(p)`** for `current` asks RenkuOS whether a wait with `B_CAN_INTERRUPT`
    would be interrupted (`thread_is_interrupted`, under the scheduler lock as
    `thread.h:183` asks). **`__fatal_signal_pending`** asks the same with
    `B_KILL_CAN_INTERRUPT`. `signal_pending_state` and `fatal_signal_pending` are Linux's
    (`sched/signal.h:399-417`, marked). For a task other than `current` it warns once and
    answers "pending", which ends a wait rather than lengthening it. Every caller found
    passes `current`.
- **A sleep where sleeping isn't allowed** (interrupts disabled, which an interrupt handler
  and a held layer spinlock both mean; preemption disabled; or no task of the thread's own,
  §3.16.1) warns once per call site, as the sleeps in §3.15 do. It then busy-waits until the
  task is running, a signal its state allows is pending, or one jiffy has passed, whichever
  comes first. Then it returns as a spurious wake. The callers loop, so the code works,
  slowly; the machine stays up, and the warning names the caller.
- **`-ERESTARTSYS` is kept inside the layer.** The device hooks (group 6) turn it and
  `-EINTR` into `B_INTERRUPTED`, which `_user_ioctl` restarts as Linux does.
- **`preempt_disable`/`preempt_enable`** use the thread's `preemption_disabled`, as NVMM
  does: count, then barrier; barrier, then count down, with the deferred reschedule at 0.
  `preemptible()` is "count 0 and interrupts enabled".
  - Interrupts disabled would also stop preemption, but for the whole of DC's floating-point
    sections, which Linux runs with hardware interrupts enabled.
  - Pinning alone (`thread_pin_to_current_cpu`) stops migration, but another thread could
    still run in between, which breaks `dc_fpu.c`'s per-CPU depth.
- **"May this thread block?"** is one test for the whole layer: interrupts enabled and
  preemption not disabled. *Amends* §3.13, §3.14 and §3.15, which test only
  `irqs_disabled()`. A `kmalloc`, `kfree` or sleep with preemption disabled now takes the
  path for interrupts disabled, because a thread that blocks there is switched out anyway
  (`scheduler.cpp:522-530`), and `dc_fpu.c`'s count would then belong to the wrong CPU.
- **`in_interrupt()`** is the layer's interrupt mark (§3.16.1, `renku_irq_enter`): the
  layer has no soft interrupts. `in_task()` is its opposite. `in_atomic()` is "may not
  block" from the test above.
- **`cond_resched`** returns 0, as Linux's preemptible build does (`sched.h:2168-2175`):
  RenkuOS preempts kernel threads (`PREEMPT_VOLUNTARY_BUILD` row, §3.11).
  **`yield`** is Linux's two lines over `thread_yield`. **`io_schedule_timeout`** is
  `schedule_timeout` without the accounting. `might_sleep` stays as §3.11 left it.

**What a hostile program could do:**
- **Make its own threads wait, and only those.** Its timeouts reach `schedule_timeout`
  through Linux's own conversions, which clamp: for example `drm_timeout_abs_to_jiffies`
  stops at `MAX_SCHEDULE_TIMEOUT - 1` (`drm_syncobj.c:1203-1226`). The µs conversion
  saturates, so no timeout wraps into a short or negative one.
- **Interrupt its own waits with signals:** the ioctl ends with `-ERESTARTSYS`, after
  Linux's cleanup, and is restarted. It loops only itself.
- **Name a task: it can't.** Tasks are kernel objects reached through the driver's own
  structures, never by an id from the program. A wake reaches a task only through a wait
  entry the waiter made. A task kept by `get_task_struct` after its thread has left the
  layer still holds its variable, with no entry on it, so a late wake does nothing.
- **Hang a wait without a timeout on a GPU that never answers.** An uninterruptible wait,
  `wait_event` or `wait_for_completion`, can't be killed, as on Linux. The program's thread
  then stays in the driver until the GPU scheduler's timeout resets the job. This is
  Linux's behaviour, kept; it isn't made worse.
- **Make the driver hold preemption off longer:** only through work the driver does under
  it, as on Linux, for example DC's mode checks for a program that is DRM master.

**Tests (host):**
- wait queues: wake one exclusive waiter, wake all, `wake_up_interruptible` leaving an
  uninterruptible waiter asleep, `wait_event_timeout`'s three return values,
  `wait_event_interruptible_locked`;
- no missed wake: threads waiting and waking in many rounds, each round finishing, with a
  watchdog that fails instead of hanging;
- completions: before and after the wait, counted, `complete_all`, `reinit_completion`,
  `try_wait_for_completion`, timeouts;
- `schedule_timeout`: running (no sleep), negative (message, 0), `MAX_SCHEDULE_TIMEOUT`,
  past `INT64_MAX` µs (no timeout), the remaining time;
- signals: interruptible ends at once with `-ERESTARTSYS`, killable only for a kill, and
  uninterruptible for neither; a signal during the wait ends it;
- a wake from the harness's interrupt context;
- sleeping where it isn't allowed: one warning per site, no RenkuOS wait, a return within
  one jiffy;
- `preempt_disable` nesting, the reschedule at the outermost `preempt_enable`, and
  `kmalloc` taking the reserve inside;
- the `drm_syncobj` pattern: `current` stored, woken by `wake_up_process` from another
  thread;
- planted bugs (`tests/host/mutations.tsv`).

**As built** (2026-12-06):
- **Linux's code, unchanged:**
  - `wait.h`, `swait.h`, `completion.h` and `sched/debug.h` are taken whole
    (`config/taken-headers.tsv`);
  - `layer/src/linux/wait.c` holds `kernel/sched/wait.c:10-227` and `:236-411`. It leaves
    out `__wake_up_pollfree` (`:229-234`, for epoll, which RenkuOS hasn't got), and
    `wait_woken` with its two wake functions, which were to come with kthreads (part 3),
    but no ported code calls them (§3.16.3);
  - `swait.c` holds `kernel/sched/swait.c:7-145`, and `completion.c` holds
    `kernel/sched/completion.c:21-358`;
  - `layer/src/linux/sched_internal.h` holds the `WF_` flags (`kernel/sched/sched.h:2525-2533`)
    and three declarations (`:3882-3885`).

  Each is a marked block, checked by `tools/check-linux-blocks.py`.
- **The layer's own:**
  - `layer/src/linux/sched.c`: `try_to_wake_up`, `schedule_timeout`, `schedule`, `yield`
    and the signal check. Linux's `wake_up_process`, `wake_up_state` and
    `default_wake_function` are marked blocks there (`core.c:4568-4577`, `:7614-7619`).
  - New headers: `linux/preempt.h` and `linux/lockdep.h`. `lockdep.h` refuses to build
    with `LOCKDEP` or `PROVE_LOCKING`, and holds Linux's no-lockdep lines as marked blocks.
  - The layer's `linux/sched.h` gains the task's wait lock and condition variable, the
    state stores without their debug checks, and Linux's `cond_resched` (marked).
  - `layer/src/renku/sched.cpp` is the RenkuOS side. It passed the host syntax check only.
- **The harness** stands in for:
  - `ConditionVariableEntry::Wait`: a wake already given wins, then a signal the flags
    allow, then the timeout (`condition_variable.cpp:175-211`);
  - each thread's signals and kills, sent from another thread;
  - the preemption count: a blocking call with it above 0 fails the test;
  - `thread_yield`, counted.

  On the fake clock a timeout moves the clock on by its length, and a test can make the
  next one wake late, as a thread does when the scheduler picks it after its deadline.
- **Found while building:**
  - **The waiter's last "set running" takes the wait lock.** A wake notifies the variable
    under that lock. Once the waiter holds it, no notify is still inside the variable
    (`condition_variable.cpp:417-431`), so the task can be freed after its thread leaves.
  - **The warning is once per return address, not per call site.** `wait_for_completion`
    passes `schedule_timeout` as a function pointer (`completion.c:132`), so a macro at
    each call site can't work. A tail call makes the address the caller's caller; the host
    test keeps its sleeper from becoming one.
  - **The layer has no `dump_stack`.** A negative timeout prints Linux's message and then
    the caller, as `%pS`.
  - **A static task never sleeps on its variable;** a wake to one only sets its state.
  - **`renku_enter` uses the may-block test,** because `get_thread_info` locks the thread.
  - **`__sched` puts `completion.c`'s functions in `.sched.text`.** The section check
    allows it. Where the add-on's link places it is to be checked, as for `.init.text`.
  - **The `cond_resched` block was marked a line short.** It was marked `:2176-2179`, and
    so started on a blank line and left out the closing `})`. Linux's macro is
    `sched.h:2177-2180`. The checker had passed it, because the lines it held matched.
    `check-linux-blocks.py` now reports a block whose last line continues (ends in a
    backslash) as cut short.

#### 3.16.3 The layer's threads: kthreads, timers, workqueues and hrtimers

**What the ported code asks** (the imported files, 2026-12-06; calls, not mentions; every file
named is compiled, `objects.tsv`):
- **Workqueues,** the most used:
  - `INIT_WORK` 52, `INIT_DELAYED_WORK` 32, `INIT_WORK_ONSTACK` 2 (`drm_framebuffer.c:464`,
    `:819`), `DECLARE_WORK` 1 (`drm_client_sysrq.c:30`);
  - `schedule_work` 37, `schedule_delayed_work` 47, `queue_work` 26, `queue_delayed_work` 5,
    `mod_delayed_work` 10;
  - `cancel_work` 5, `cancel_work_sync` 12, `cancel_delayed_work` 16,
    `cancel_delayed_work_sync` 75, `disable_delayed_work_sync` 4 and `enable_delayed_work` 2
    (`amdgpu_dm_ism.c:568-629`, `cec-adap.c:996`);
  - `flush_work` 23, `flush_delayed_work` 9, `flush_workqueue` 3, `drain_workqueue` 2
    (`amdgpu_device.c:4279`, `ttm_device.c:260`);
  - `work_pending` (`gfx_v8_0.c:6659`), `delayed_work_pending` (`amdgpu_dm_irq.c:1424`),
    `work_busy` (`amdgpu_dev_coredump.c:558`), `current_work` (`drm_probe_helper.c:880`).
- **The queues it makes:**
  - ordered: the GPU scheduler's, one per scheduler, `WQ_MEM_RECLAIM`
    (`sched_main.c:1087-1089`); `create_singlethread_workqueue` 5 (`amdgpu_reset.c:289`;
    `amdgpu_dm.c:729`, `:752`, `:764`; `amdgpu_dm_irq.c:1221`); `drm_dp_mst_wq`
    (`drm_dp_mst_topology.c:5756`);
  - unbound: `ttm`, `WQ_MEM_RECLAIM | WQ_HIGHPRI | WQ_UNBOUND`, at most 16 active
    (`ttm_device.c:220-221`); DC's `amdgpu_dm_irq` (`WQ_HIGHPRI`) and `amdgpu_dm_vmin_vmax`
    (`amdgpu_dm_irq.c:401-407`);
  - the system ones: `system_percpu_wq` (through `schedule_work`, and
    `drm_self_refresh_helper.c:221`, `drm_probe_helper.c:629`, `amdgpu_dm_irq.c:1416`, and the
    GPU scheduler's timeouts, `sched_main.c:1110`), `system_dfl_wq` 12 (for example
    `amdgpu_irq.c:548`, `drm_atomic_helper.c:2316`), `system_long_wq` 5
    (`drm_dp_mst_topology.c`, `drm_writeback.c:576`).
  - No call names a CPU: `queue_work_on`, `schedule_work_on` and `queue_delayed_work_on` are
    reached only through `workqueue.h`'s inlines, with `WORK_CPU_UNBOUND`.
- **Kthreads:** `kthread_run`, `kthread_should_stop` and `kthread_stop` in RAS
  (`ras_process.c:202-270`) and CEC (`cec-core.c:299-314`, `:431-433`; `cec-adap.c:493-607`,
  `:1654`).
- **A kthread worker per CRTC:** `kthread_run_worker` then `sched_set_fifo`
  (`drm_vblank_work.c:282-290`); `kthread_queue_work`, `kthread_flush_work`,
  `kthread_cancel_work_sync`, `kthread_flush_worker` (`:62-255`); `kthread_destroy_worker`
  (`drm_internal.h:128`).
- **Timers,** in three places (§3.15): `timer_setup`, `mod_timer`, `timer_delete`,
  `timer_delete_sync`, `timer_pending` (`drm_vblank.c:533-1281`, `amdgpu_fence.c:192-894`,
  `amdgpu_ring_mux.c:127-170`). Every `delayed_work` holds one too (`workqueue.h:114-121`).
- **One hrtimer:** DRM's vblank timer (`drm_vblank.c:2180-2280`, reached from
  `drm_vblank_helper.c:129`, `:145`): `hrtimer_setup` with `CLOCK_MONOTONIC` and
  `HRTIMER_MODE_REL`, `hrtimer_start`, `hrtimer_forward_now`, `hrtimer_active`,
  `hrtimer_try_to_cancel`, `hrtimer_cancel`.
- **Not asked for:** `wait_woken` and `woken_wake_function` are only declared
  (`wait.h:1229-1230`). §3.16.2 said they would come with kthreads: no ported code calls
  them, so they stay out.

**Linux's rules** (`linux-7.3`):
- **Kthreads** (`kernel/kthread.c`):
  - `kthread_create_on_node` makes a thread that waits, uninterruptibly, for its first
    `wake_up_process` before calling `threadfn` (`:380-439`). `kthread_run` wakes it at once
    (`kthread.h:69`). It returns the task or `ERR_PTR(-ENOMEM)`/`ERR_PTR(-EINTR)`
    (`:548`).
  - `kthread_stop` takes a task reference, sets `KTHREAD_SHOULD_STOP`, sets
    `TIF_NOTIFY_SIGNAL`, wakes the thread and waits for its `exited` completion. It returns
    `threadfn`'s result, or `-EINTR` if the thread was never woken, in which case `threadfn`
    never runs (`:733-766`, `:431-438`). `TIF_NOTIFY_SIGNAL` makes `signal_pending` true
    (`include/linux/sched/signal.h:387-396`), so the thread's interruptible waits end.
  - A thread that returns on its own is freed at its last reference: "If threadfn() may
    call kthread_exit() itself, the caller must ensure task_struct can't go away"
    (`:741-742`). CEC's configuration thread clears its pointer under its lock before
    returning (`cec-adap.c:1616`, `:1630`), so it is never stopped after.
  - `sched_set_fifo` gives `SCHED_FIFO` at `MAX_RT_PRIO / 2`, the middle of the real-time
    range (`kernel/sched/syscalls.c:812-816`; `include/linux/sched/prio.h:16`).
  - The kthread worker (`:958-1608`) is plain code over a raw spinlock, lists,
    `wake_up_process`, completions and timers: a loop that runs one work at a time
    (`kthread_worker_fn`, `:985-1045`), flushes by queueing a completion behind the work
    (`:1334-1363`), and cancels with a `canceling` count that blocks queueing meanwhile
    (`:1373-1391`, `:1490-1525`).
- **Timers** (`kernel/time/timer.c`):
  - `timer_pending` is `workqueue.h`'s and `timer.h`'s inline test of `timer->entry`
    (`timer.h:145-148`). A pending timer is linked there; removal sets `entry.pprev` to NULL
    (`detach_timer`, `:885-895`).
  - `mod_timer` returns 1 if the timer was pending, 0 if not (`:1166-1196`); a timer whose
    `function` is NULL (shut down) is never armed again (`:1057-1058`, `:1091-1092`). `add_timer` warns
    if it is pending (`:1245-1250`).
  - `timer_delete` returns whether it was pending and doesn't wait (`:1360-1407`).
    `timer_delete_sync` also waits, by spinning, for a running callback
    (`:1591-1630`, `:1451-1470`), and warns in a hard interrupt unless the timer is
    `TIMER_IRQSAFE` (`:1611`). `timer_shutdown(_sync)` also sets `function` to NULL.
  - **Callbacks run in soft-interrupt context:** with interrupts enabled, or with them
    still disabled for a `TIMER_IRQSAFE` timer (`expire_timers`, `:1766-1805`). The base
    marks the timer running for `timer_delete_sync` (`:1781`). A callback may free its
    timer (`:1729-1735`). A changed preemption count is warned about and repaired
    (`call_timer_fn`, `:1754-1763`).
  - A timer fires at a tick at or after `expires`, late by up to its wheel level's
    granularity (`:64-81`). One past the wheel's range, about 41 days at `HZ` 1000, is
    expired at the range's end (`:93-97`, `:104`).
- **Workqueues** (`kernel/workqueue.c`, `Documentation/core-api/workqueue.rst`):
  - **The work word.** `work->data` holds `PENDING` and, while queued, a pointer to the
    queue with a flush colour; off queue, the disable count and the last pool
    (`workqueue.h:26-108`). `work_pending` reads `PENDING` inline (`:356-357`).
  - **Queueing** succeeds only if it sets `PENDING` and the work isn't disabled
    (`queue_work_on`, `:2491-2507`). It is done with interrupts disabled (`:2339-2344`). A
    queue being drained or destroyed takes only work queued from its own work items, and
    warns for anything else (`:2351-2366`).
  - **A delayed work** queues at once for a delay of 0, "for both optimization and
    correctness" (`:2607-2619`); otherwise it arms its timer, which is `TIMER_IRQSAFE`
    (`workqueue.h:318-324`) and whose callback queues the work (`:2591-2597`).
  - **Cancel** takes `PENDING` from any state: from the timer by `timer_delete`, from a
    list under the pool lock, or by busy-retrying while another CPU is between the two
    (`try_to_grab_pending`, `:2136-2223`). The retry is short only because the timer is
    irq-safe and callers keep interrupts disabled (`:2125-2131`). The `_sync` forms then
    wait for a running instance, with the work disabled meanwhile (`:4552-4574`).
    `disable_work` counts up to 65535 and `enable_work` back down; a disabled work isn't
    queued (`:4515-4531`, `:4658-4707`).
  - **Flush** inserts a barrier work right behind the work, or at the head of the list of
    the worker running it, and waits for its completion (`:3964-4015`, `:4346-4453`).
    `flush_workqueue` waits for everything queued before the call, "not livelocked by new
    incoming ones" (`:4134-4139`). `drain_workqueue` flushes until the queue is empty,
    warning after 10, then each 100, tries (`:4302-4343`).
  - **Running a work:** the worker records the work and its function, clears `PENDING`,
    then calls the function, which may requeue or free the work (`:3285-3454`,
    `:3296-3302`). A work is never run by two workers at once, system-wide, while it keeps
    its function and queue (`workqueue.rst:772-786`): a worker that picks one already
    running elsewhere hands it to that worker (`find_worker_executing_work`, `:1129-1141`,
    matching work and function).
  - **Concurrency:** up to `max_active` items of a queue run at once, 1024 by default, at
    most 2048 (`workqueue.h:418-429`; `:5770-5778`). An ordered queue runs one at a time in
    queue order (`workqueue.rst:265-269`; `alloc_ordered_workqueue`, `workqueue.h:597-598`).
    Work items of one queue may block on each other: "when the last running worker goes
    to sleep, it immediately schedules a new worker" (`workqueue.rst:123-134`).
  - **Workers are made by workers.** Before running work, a worker makes sure the pool
    keeps an idle one, creating it if needed (`worker_thread`, `:3505-3577`;
    `may_start_working`, `:958-961`; `maybe_create_worker`, `:3165-3195`). On failure it
    retries each second (`CREATE_COOLDOWN`, `:119`) and, after 10 ms and then each 100 ms
    (`MAYDAY_INITIAL_TIMEOUT`, `MAYDAY_INTERVAL`, `:115-118`), hands the waiting work of
    each `WQ_MEM_RECLAIM` queue to that queue's own rescuer thread, made with the queue
    (`init_rescuer`, `:5784-5825`; `rescuer_thread`, `:3656-3754`). Idle workers beyond two,
    and beyond a quarter of the busy ones, exit after five minutes (`:112-113`, `:976-983`).
  - `WQ_HIGHPRI` workers run at nice −20 (`HIGHPRI_NICE_LEVEL`, `:128`). The system queues
    are made at boot: `system_percpu_wq` (per CPU, 1024), `system_long_wq` (per CPU),
    `system_dfl_wq` (unbound, 2048) (`:8224-8240`).
  - `destroy_workqueue` drains, stops the rescuer, and refuses to free a queue still busy
    (`:6138-6210`). It doesn't cancel delayed work whose timer is still armed
    (`:6127-6136`).
- **Hrtimers** (`kernel/time/hrtimer.c`):
  - Without `HRTIMER_MODE_SOFT` a callback runs in hard-interrupt context, interrupts
    disabled (`__hrtimer_setup`, `:1908-1948`; `__run_hrtimer`, `:2032-2103`). A relative
    `CLOCK_REALTIME` timer becomes `CLOCK_MONOTONIC` (`:1929-1934`).
  - `HRTIMER_RESTART` requeues it at its (forwarded) expiry (`:2089-2090`).
    `hrtimer_forward` returns the overruns and moves the expiry past `now`, by at least
    `hrtimer_resolution` (`:1088-1120`).
  - `hrtimer_active` is true while queued or running (`:1997-2012`).
    `hrtimer_try_to_cancel` returns 0 (inactive), 1 (dequeued) or −1 (callback running)
    (`:1645-1672`); `hrtimer_cancel` retries with `cpu_relax` (`:1779-1790`,
    `hrtimer.h:176-179`).
  - DRM's vblank timer relies on this: it spins `while (hrtimer_active)
    hrtimer_try_to_cancel` (`drm_vblank.c:2238-2239`), and its cancel doesn't wait, to
    avoid a lock cycle (`:2267-2278`).
- **Freezing:** `kthread_worker_fn` calls `try_to_freeze` (`kthread.c:1042`). `FREEZER` is
  `PM_SLEEP || CGROUP_FREEZER` (`kernel/Kconfig.freezer:2-3`). The port has `PM` and
  `SUSPEND` off (`port-config.tsv`), so `FREEZER` is off too, and `freezer.h` gives its stubs
  (`include/linux/freezer.h:78-92`).

**What RenkuOS offers** (`renkuos-source` c661e7e8):
- **Kernel threads:** `spawn_kernel_thread(function, name, priority, arg)`
  (`headers/os/drivers/KernelExport.h:180`) makes a suspended thread in the kernel team;
  `resume_thread` starts it (`src/system/kernel/thread.cpp:3642-3655`). The function runs from
  `common_thread_entry`, the kernel's own code, which ends the thread when it returns
  (`:821-836`). So once the layer's entry function has returned, no add-on code is left
  on that thread.
- **Joining:** `wait_for_thread` waits on the thread's exit semaphore; if the thread is
  already gone it looks for a death entry in the caller's team, else returns
  `B_BAD_THREAD_ID` (`:2648-2750`). RenkuOS's own compat code ends its threads this way
  before unloading: the FreeBSD callout thread (`src/libs/compat/freebsd_network/callout.cpp:152-161`)
  and taskqueue threads (`taskqueue.c`, `taskqueue_terminate`).
- **The whole system has at most 4096 threads** (`thread.cpp:85`, `:1154-1169`).
- **Priorities** (`headers/os/kernel/OS.h:331-345`): normal 10, urgent display 20, and the
  real-time band from `B_REAL_TIME_DISPLAY_PRIORITY` (100) to `B_REAL_TIME_PRIORITY` (120).
  A real-time thread keeps its priority, with no penalty
  (`scheduler/scheduler_thread.h:167-169`, `:217`; `scheduler_thread.cpp:340-341`).
- **RenkuOS's own ports run these things on threads:**
  - FreeBSD callouts: one thread, `B_DISPLAY_PRIORITY`, waiting with an absolute timeout
    for the earliest callout, and woken when an earlier one is added (`callout.cpp:56-114`,
    `:241-275`). It keeps its list under a mutex, so it can't be armed from an interrupt
    handler, as Linux's timers are.
  - FreeBSD's software-interrupt and fast taskqueues: threads at `B_REAL_TIME_PRIORITY`
    (`taskqueue.c`, `init_taskqueues`).
- **Absolute timeouts:** `ConditionVariableEntry::Wait` passes `B_ABSOLUTE_TIMEOUT` on to
  `thread_block_with_timeout`, in `system_time()` µs (`condition_variable.cpp:200-201`;
  `thread.cpp:3081-3144`), the clock `jiffies` is computed from (§3.15).
- **A notify doesn't reschedule.** `NotifyAll` unblocks the waiter
  (`condition_variable.cpp:383-431`). The scheduler then sends another CPU an interrupt, but
  for the current CPU it only sets `invoke_scheduler` (`scheduler/scheduler.cpp:133-142`),
  which is acted on at interrupt exit (`arch/x86/arch_int.cpp:276`) or by
  `scheduler_reschedule_if_necessary`. That does nothing with interrupts disabled
  (`kscheduler.h:123-141`). `release_sem` calls it unless told not to (`sem.cpp:977-983`), and
  the compat taskqueue explains why: otherwise "the woken worker only runs at the next
  scheduling event, which on an idle system is the next (device) interrupt"
  (`taskqueue.c`, `taskqueue_thread_enqueue`).
- `set_thread_priority` (`thread.cpp:3579`).

**The design:**
- **Built in two steps,** because of the include graph:
  - `kthread.h` includes `err.h` and `sched.h` only, and `timer.h` includes list, ktime and
    debugobjects (`kthread.h:5-6`, `timer.h:5-10`). Neither reaches RCU, so **kthreads,
    kthread workers and timers** come first.
  - `workqueue.h` includes `rcupdate.h` (`workqueue.h:17`), and `hrtimer.h` includes
    `rbtree.h` (`:20`), which includes it too (`rbtree.h:24`). `rcupdate.h` turns on
    some 20 RCU options (`PREEMPT_RCU`, `TREE_RCU`, `TINY_RCU`, …), which are part 4's
    decisions. So **workqueues and hrtimers** are built after RCU, on what this part builds.
- **Kthreads: the layer's own, following `kthread.c`.**
  - `kthread_create_on_node` (process context, may sleep) formats the name, makes the
    task (a kernel leader, `PF_KTHREAD`, §3.16.1) in `TASK_UNINTERRUPTIBLE`, and a kthread
    record (stop bit, `threadfn`, data, result, `exited` completion). It calls
    `spawn_kernel_thread` at `B_NORMAL_PRIORITY`, as Linux's `SCHED_NORMAL` (`:409`). Then
    it puts the task in the thread map under the new thread's id, as one entry
    (§3.16.1), and resumes the thread. So the task is `current` from the thread's first
    instruction, and the creator can wake or stop it at once. A failed spawn returns
    `ERR_PTR(-ENOMEM)`, one of Linux's two documented results.
  - The thread's entry function sleeps until woken (`schedule` while not running), then
    runs `threadfn` unless the stop bit is set (result `-EINTR`), stores the result,
    completes `exited`, and leaves the layer (`renku_leave`), dropping the task's own
    reference. A `kthread_stop` holding another reference keeps the task until it returns,
    as Linux's `get_task_struct` does (`:754`).
  - `kthread_stop` and `kthread_should_stop` are Linux's lines without parking (no ported
    code parks). For a kthread being stopped, `signal_pending(current)` is true, as
    `TIF_NOTIFY_SIGNAL` makes it on Linux. **Amends §3.16.2:** the signal check asks the
    stop bit before RenkuOS.
  - **Joining before unload:** the record also holds the RenkuOS thread id, and outlives
    the task until the thread is joined with `wait_for_thread`. Joining happens:
    - at the next `kthread_create` (process context), for threads that have finished;
    - and at the layer's exit, for all of them.

    A thread the driver never stopped is reported at exit and still waited for. A hang at
    unload is safer than unmapping code under a running thread.
  - `sched_set_fifo` sets `B_REAL_TIME_DISPLAY_PRIORITY`, the first real-time priority, as
    Linux's middle real-time priority is above every normal task. Only it is defined; the
    other policy calls fail to link.
- **Kthread workers: Linux's code, taken as marked blocks** of `kernel/kthread.c`
  (GPL-2.0-only, as the blocks taken before): `__kthread_init_worker`, `kthread_worker_fn`,
  the worker's creation, queueing, flush, cancel and destroy (`:958-1074`, `:1155-1212`,
  `:1321-1418`, `:1490-1608`). `kthread_queue_delayed_work` and `kthread_mod_delayed_work`,
  which nothing calls, stay out. `FREEZER` is off, as above.
- **The callback context.** Linux runs timer callbacks in soft-interrupt context and hard
  hrtimer callbacks in hard-interrupt context. On the layer's timer thread:
  - each callback runs with preemption disabled, so a sleep in it warns and busy-waits
    (§3.16.2) as Linux would complain;
  - a per-CPU mark counts callbacks running, read by `in_interrupt()` and `in_task()`. A
    hard one is read by `in_hardirq()` too. It is per CPU, like the interrupt mark,
    because preemption is disabled for its whole span. Unlike the interrupt mark, it
    doesn't change `current`;
  - `TIMER_IRQSAFE` timers and hard hrtimers run with interrupts disabled as well.

    This is what makes Linux's busy-retries finite:
    - `try_to_grab_pending` for a delayed work;
    - `timer_delete_sync`;
    - `hrtimer_cancel`;
    - DRM's `hrtimer_active` loop.

    A callback can't be preempted, and none can run under a thread that spins with
    interrupts disabled on the same CPU.
- **Timers: one layer thread, as RenkuOS's callout thread, with Linux's rules.**
  - One timer lock (a layer spinlock, so interrupts disabled: timers are armed from
    interrupt handlers). Pending timers are on one list sorted by `expires`, linked through
    `timer->entry`, so `timer_pending` stays Linux's inline. Insertion is linear: the
    ported code has a few hundred delayed works at most. A timer fires at the first jiffy
    at or after `expires`, at any distance. That is never earlier than Linux's wheel fires
    it, and never later by more than the thread's wake-up.
  - `timer_init_key`, `mod_timer`, `add_timer`, `add_timer_global`, `timer_delete`,
    `timer_delete_sync`, `timer_shutdown` and `timer_shutdown_sync` keep Linux's return
    values, warnings and shutdown rule. The running timer is recorded for
    `timer_delete_sync`, which spins, as Linux's (`del_timer_wait_running` is
    `cpu_relax` without `PREEMPT_RT`, `:1566`).
  - The thread runs at `B_REAL_TIME_PRIORITY`, as RenkuOS's software-interrupt taskqueue.
    It runs every expired timer, then waits for the earliest expiry (with a relative
    timeout, *as built* below). Arming a timer that becomes the earliest notifies it, under the timer lock,
    so no arming is missed between its check and its wait.
  - A changed preemption count or interrupt state after a callback is warned about and
    repaired, as `call_timer_fn` does.
- **Wakes reschedule.** *Amends §3.16.2:* `try_to_wake_up`, and the timer thread's and
  workers' notifies, call `scheduler_reschedule_if_necessary` after their lock is dropped,
  as `release_sem` does. It does nothing with interrupts disabled, so a wake under a
  spinlock is acted on at the next interrupt, as RenkuOS's `B_DO_NOT_RESCHEDULE` wakes are.
  With preemption disabled the scheduler defers it (`scheduler.cpp:517-521`).
- **Workqueues (second step): the layer's own, following `workqueue.c`'s structure.**
  `workqueue.c` is built on per-CPU pools, CPU masks, pods, the scheduler's sleep hooks
  and sysfs, none of which the layer has. So its functions are written again from the
  lines cited above, keeping:
  - `workqueue.h` unchanged, and the work word's encoding (`PENDING`, queue pointer and
    colour while queued; disable count off queue), so `work_pending` and the disable
    rules are Linux's;
  - `try_to_grab_pending`, queueing with interrupts disabled, delayed work through an
    irq-safe timer, `mod_delayed_work`'s and the cancels' return values;
  - barriers for `flush_work`, behind the work or at the head of its worker's list, with
    Linux's `LINKED` bit so a moved work keeps its barrier;
  - non-reentrance: a worker that picks a work running elsewhere hands it over;
  - `max_active` per queue, with the clamp and its warning; ordered queues one at a
    time, in order; draining and destroying with Linux's warnings.

  **Different from Linux, with reasons:**
  - **All queues behave as Linux's unbound ones,** in two pools: normal at
    `B_NORMAL_PRIORITY`, and `WQ_HIGHPRI` at `B_URGENT_DISPLAY_PRIORITY`, the top of the
    non-real-time band, as nice −20 is Linux's top. Per-CPU pools need the scheduler to
    say when a worker sleeps (`workqueue.rst:123-134`), which RenkuOS's doesn't. No ported
    call names a CPU. Linux promises no serialization of a per-CPU queue's items: they run
    at once on different CPUs, and on the same CPU after a sleep. So nothing correct can
    depend on it.
  - **Flush colours:** flushers of a queue take turns under a mutex, so two colours are
    enough. Linux's 16 colours let flushers overlap, which only saves time.
    *As built:* Linux's 16 colours, taken whole (below).
  - `WQ_BH` is refused (`alloc_workqueue` returns NULL with a warning). The layer has no
    soft interrupts, and no ported code asks for it. `WQ_FREEZABLE` does nothing without
    `FREEZER`.

  Workers are made by workers, with Linux's numbers. The pools start with one idle worker
  each. Each `WQ_MEM_RECLAIM` queue gets its rescuer thread when it is made. Each worker is
  a layer kthread, and `current_work` reads the worker of the current task.
- **Hrtimers (second step):** on the same thread, queued by expiry in nanoseconds with
  Linux's own `lib/timerqueue.c` and `lib/rbtree.c` (GPL-2.0-or-later), which come with RCU.
  - Hard mode by default, soft with `HRTIMER_MODE_SOFT`, as above.
  - `CLOCK_MONOTONIC`, and `CLOCK_BOOTTIME`, which is monotonic here (§3.15). A relative
    `CLOCK_REALTIME` timer becomes monotonic, as Linux's does. Any other clock is refused
    with a warning, and such a timer is never armed. No ported code uses one.
  - `hrtimer_forward` is Linux's lines. `hrtimer_resolution` is 1000 ns, since RenkuOS's
    timeouts are in µs.
- **Unloading:** the layer's exit destroys its system queues, stops the timer thread
  (warning about any timer still pending, whose callback would be in unloaded code), then
  joins every thread it made.

**What a hostile program could do:** in M1 no program reaches any of this (no ioctl). From M2:
- **Make work, through the driver's own paths:** fences, page flips, hotplug. Each work item
  is a driver object, queued at most once while pending, so a program can't queue one
  twice.
- **Make the layer make threads.** A worker is added only while work is waiting and every
  worker is busy, as on Linux. A program that makes many work items block at once could
  push the worker count up, against RenkuOS's limit of 4096 threads for the whole
  system. Linux bounds this only by `max_active` (1024 or 2048 per system queue) and
  memory. *For the person before M2:* whether to cap the pools below RenkuOS's limit. A
  cap could deadlock work items that wait on each other, which Linux allows.
- **Time:** no program value sets a timer's expiry directly; DRM's timers are set from the
  driver's own constants and the mode's frame time.

**Tests (host):**
- kthreads: a thread doesn't run before its wake; `kthread_stop` before the wake returns
  `-EINTR` without running `threadfn`; `kthread_stop` returns `threadfn`'s result; an
  interruptible wait ends at `kthread_stop`; a thread that returns on its own is freed and
  joined; the priorities asked of RenkuOS;
- kthread workers: run in order, flush, cancel while running, destroy;
- timers: fire at, not before, their jiffy; `mod_timer`'s and `timer_delete`'s returns;
  shutdown; `timer_delete_sync` waiting for a running callback; a callback that re-arms or
  frees its timer; `TIMER_IRQSAFE` with interrupts disabled; a sleep in a callback warns;
  `in_interrupt` in a callback; an earlier timer waking the thread;
- wakes asking for a reschedule only with interrupts enabled;
- planted bugs (`tests/host/mutations.tsv`).

Workqueue and hrtimer tests come with their step.

**As built, step 1** (kthreads, kthread workers and timers, 2026-12-06):
- **Linux's code, unchanged:**
  - taken headers (`config/taken-headers.tsv`): `kthread.h`, `timer.h`, `timer_types.h`,
    `debugobjects.h`, `debug_locks.h`, `freezer.h`, `nodemask_types.h`, `cpumask_types.h`,
    `threads.h`, `vdso/processor.h` and x86's `asm/vdso/processor.h` (`cpu_relax`, the
    `pause` instruction, `:10-19`);
  - `layer/src/linux/kthread.c` holds eight blocks of `kernel/kthread.c`:
    - `enum KTHREAD_BITS` and `to_kthread` (`:76-86`), `kthread_should_stop`
      (`:141-152`), `kthread_create_on_node` (`:527-564`);
    - the worker: `:958-968`, `:970-1098`, `:1150-1213`, `:1316-1418`, `:1490-1609`. The
      design's `:1321` start missed `struct kthread_flush_work` (`:1316-1319`), which the
      flush needs;
  - `layer/src/linux/timer.c` holds nine blocks of `kernel/time/timer.c`: the
    `MOD_TIMER_` flags (`:1013-1015`), and the thin wrappers `mod_timer`, `add_timer`,
    `add_timer_global`, `timer_delete`, `timer_shutdown`, `timer_delete_sync_try`,
    `timer_delete_sync` and `timer_shutdown_sync`, over the layer's own `__mod_timer`,
    `__timer_delete` and `__timer_delete_sync`;
  - the layer's `sched.h` declares `sched_set_fifo` as Linux's line (`sched.h:1965`).

  Each is a marked block, checked by `tools/check-linux-blocks.py`. Both files are
  GPL-2.0, as their Linux sources are, with those sources' credits.
- **Configuration** (`config/port-config.tsv`): `FREEZER`, `CGROUP_FREEZER`,
  `BLK_CGROUP`, `HOTPLUG_CPU`, `NO_HZ_COMMON`, the three `DEBUG_OBJECTS` options and
  `DEBUG_LOCKING_API_SELFTESTS` off; `NODES_SHIFT` unset, as it depends on `NUMA`
  (`arch/x86/Kconfig:1552`), which the port leaves off, so `MAX_NUMNODES` is 1 and
  `NUMA_NO_NODE` −1 (`nodemask_types.h:7-15`); `NR_CPUS` 64, as Linux's build and RenkuOS's
  `SMP_MAX_CPUS` (`headers/private/kernel/boot/platform/efi/platform_kernel_args.h:21`);
  `CPUMASK_OFFSTACK` and `BASE_SMALL` off, as Linux's build.
- **The layer's own:**
  - `kthread.c`: the record (Linux's `struct kthread` fields from `flags` to `exited`, then
    the thread id, a count of two references, `finished`, the list link and the name),
    creation, the thread's entry, `kthread_stop`, the joins, `sched_set_fifo`;
  - `timer.c`: the base, `timer_init_key`, `__mod_timer`, the deletes, `call_timer_fn` and
    the timer thread, and `renku_timer_init` and `renku_timer_exit`;
  - `task.c`: a kthread's task made before its thread runs, then attached to the thread map
    under the new id; the per-CPU callback mark, with `in_hardirq` now its own test;
  - `sched.c`: the reschedule after a wake, and a stopping kthread's `signal_pending`;
  - `clock.c`: `renku_ns_until_jiffy`, beside `renku_jiffies`, so the jiffy's formula is in
    one place;
  - the bridge's thread calls, and `layer/src/renku/thread.cpp`, the RenkuOS side. It passed
    the host syntax check only.
- **Found while building:**
  - **The timer thread waits with a relative timeout, not an absolute one.** RenkuOS's
    `system_time()` (µs, which `B_ABSOLUTE_TIMEOUT` reads) and `system_time_nsecs()` (ns,
    which `jiffies` is computed from) read the same TSC through two factors, each rounded to
    an integer on its own (`src/system/libroot/os/arch/x86_64/system_time.cpp:14-51`,
    `:62-77`). So the two clocks can drift apart slowly; how far was not measured. An absolute
    deadline in µs, computed from the ns clock, could then end the wait before the jiffy,
    and the thread would spin until the ns clock caught up. A relative wait, computed from
    one ns reading and rounded up to whole µs, differs only by the factors' difference over
    the wait itself. The existing `renku_condvar_wait` does it; the planned absolute-wait
    bridge call was not added.
  - **Interrupts are disabled before the timer lock is taken.** The layer's spinlocks save
    the interrupt state at a CPU's first acquire and restore it at the last release
    (`layer/src/renku/lock.cpp`, `irq_enter` and `irq_leave`). A plain unlock between
    "mark running" and an IRQSAFE callback would enable interrupts for a moment, and an
    interrupt handler there calling `timer_delete_sync` on that timer would spin forever:
    what `TIMER_IRQSAFE` exists to prevent (`timer.h:31-33`). With `local_irq_save` first,
    the unlock leaves them disabled, as Linux's `raw_spin_unlock` does (`timer.c:1792-1796`).
  - **A kernel thread leaves no death entry** (`thread.cpp:2212`, `:2353-2366`). So
    `wait_for_thread` on one that has ended returns `B_BAD_THREAD_ID`, which the bridge
    reports as joined. On one still ending, it waits on the exit semaphore
    (`:2747-2759`). Either way no add-on code is left on it.
  - **`set_thread_priority` returns the old priority on success**
    (`scheduler/scheduler.cpp:174-221`), so the bridge returns 0 for any value not below 0.
  - **`kthread_run` followed at once by `kthread_stop` may return `-EINTR`**, on Linux too:
    the stop bit is read after the first wake (`kthread.c:432-433`). A test that stopped at
    once failed for that reason, and now waits for the thread to run.
  - **`struct cpumask` comes through the interrupt headers.** Linux's `timer.h` names it
    (`:191-198`) and reaches it through `asm/irqflags.h` → `asm/paravirt.h` →
    `linux/cpumask.h` (seen with `gcc -H` on Linux's build). The layer's `irqflags.h`
    includes `cpumask_types.h` there, and its `sched.h` at Linux's `sched.h:16`.
    `struct completion` is declared in the layer's `sched.h`, as Linux's task's
    `vfork_done` field declares it (`sched.h:1120`).
  - **The worker blocks call three tracepoints.** Tracepoints are their own design
    (§3.2), not built yet; `kthread.c` defines the empty forms Linux gives without them
    (`tracepoint.h:443-447`), with the events' prototypes
    (`include/trace/events/sched.h:64-67`, `:93-95`, `:119-121`).
    `include/trace/events` was added to the sparse checkout for this (SOURCES.md).
  - **The name is formatted into RenkuOS's 32 bytes,** not with `kvasprintf`, which the
    layer hasn't got. Linux keeps the full name only for `get_kthread_comm`, which no
    ported code calls.
  - `timer_init_key` keeps no CPU in the timer's flags: the layer has one base.
  - `__kthread_create_on_node` joins finished threads first, so it refuses to run where
    the thread may not block: a warning and `-ENOMEM`.
- **The harness** stands in for:
  - spawning: a suspended pthread that tells its id, and runs when resumed;
  - joining: waits for the thread's end; an unknown or joined id counts as gone;
  - priorities, recorded;
  - `scheduler_reschedule_if_necessary`, counted apart when interrupts are disabled.

**As built, step 2** (workqueues and hrtimers, 2026-12-06):
- **Linux's code, unchanged:**
  - taken headers: `workqueue.h`, `workqueue_types.h`, `hrtimer.h`, `hrtimer_types.h`,
    `hrtimer_rearm.h`, `rbtree.h`, `rbtree_types.h`, `rbtree_augmented.h`, `timerqueue.h`,
    `timerqueue_types.h`, `hashtable.h`, `restart_block.h` and `sched/prio.h`;
  - imported and built: `lib/rbtree.c` and `lib/timerqueue.c` (GPL-2.0-or-later), added to
    the builtin objects and to the RenkuOS build's `LIB_OBJS`;
  - `layer/src/linux/workqueue.c` (GPL-2.0-only) holds 27 blocks of `kernel/workqueue.c`:
    the work word's helpers, `try_to_grab_pending`, the cancels, disables and enables,
    barriers and `flush_work`, `__flush_workqueue` and `drain_workqueue`, `queue_work_on`,
    `queue_work_node`, `delayed_work_timer_fn`, `queue_delayed_work_on`,
    `mod_delayed_work_on`, the idle and mayday timers, `maybe_create_worker`,
    `assign_rescuer_work`, `process_scheduled_works`, `current_work`, `work_busy`,
    `pwq_busy`, `wq_clamp_max_active`, and `struct worker` with `current_wq_worker`
    (`workqueue_internal.h:24-73`);
  - `timer.c` adds four blocks of `kernel/time/hrtimer.c`: `ktime_add_safe` (`:361-378`),
    `hrtimer_cb_get_time` (`:1902-1906`), `hrtimer_forward` (`:1069-1121`) and
    `hrtimer_cancel` (`:1771-1791`);
  - `kthread.c` adds `kthread_data` (`kthread.c:226-238`), and `sched.c`
    `schedule_timeout_interruptible` and `schedule_timeout_uninterruptible`
    (`kernel/time/sleep_timeout.c:117-130`, `:147-160`), which only `workqueue.c` calls.
- **Configuration:** `HRTIMER_REARM_DEFERRED` off (`kernel/time/Kconfig:54-57`: it needs
  `GENERIC_ENTRY`, off here); `TIMERFD`, `TIME_LOW_RES`, `DEBUG_OBJECTS_WORK` and
  `WQ_WATCHDOG` off; `SYSFS` on, as Linux's build (its stubs come with the device model).
- **The layer's own:**
  - `workqueue.c`: the structures (Linux's field names, only the fields used), the two
    static pools, `get_work_pool`, the kicks, `get_pwq` and `put_pwq`, the `nr_active`
    count, `insert_work`, `__queue_work`, `__queue_delayed_work`, the workers' creation,
    attachment, death and cull, `process_one_work`, `worker_thread`, `rescuer_thread`,
    `alloc_workqueue` and `destroy_workqueue`, and `renku_workqueue_init` and `_exit`;
  - `flush_delayed_work`: Linux's (`:4485-4493`) calls `local_irq_disable`, which the layer
    hasn't got (a general one would need a bridge call that enables interrupts), so it is
    the same lines with `local_irq_save` and `local_irq_restore`;
  - `timer.c`: the hrtimers' clock bases, `hrtimer_setup` and `_on_stack`,
    `hrtimer_start_range_ns`, `hrtimer_try_to_cancel`, `hrtimer_active`, and their run on
    the timer thread (`run_hrtimer`, `call_hrtimer_fn`);
  - `percpu-defs.h`: only `DECLARE_PER_CPU_SECTION` and `DECLARE_PER_CPU`, Linux's lines
    (`:94-95`, `:105-106`) without the section attributes, for `hrtimer.h`. Definitions
    and accessors wait for the per-CPU design;
  - `tools/expand-linux-blocks.py` writes a layer file from a template whose lines
    `@@ <path>:<first>-<last>` become the marked blocks.
- **Different from the design:**
  - **Linux's 16 flush colours, not two under a mutex.** `__flush_workqueue` is taken
    whole as a block, so flushers overlap as on Linux. It needed no change, and the
    two-colour version would have been the layer's own code.
  - **One hrtimer queue,** not one per clock: the layer's two clocks read the same time
    (`clock.c`, no suspend). It runs the earliest hrtimer once its soft expiry has passed
    and waits for its hard expiry, as Linux's `__hrtimer_run_queues` does
    (`hrtimer.c:2115-2129`); a due hrtimer runs before a due jiffy timer.
  - `queue_work_node` is provided: `ttm_bo.c:310` calls it, which the design's list missed.
- **Found while building:**
  - **The timer thread left an IRQSAFE callback's section open** (fixed in its own commit).
    Since §3.16.4 each `local_irq_save` counts an atomic section, and the thread saved
    twice around an IRQSAFE callback and restored once. Every delayed work's timer is
    IRQSAFE, so the first one to fire would have stopped every RCU grace period for good.
    `test_workqueue`'s RCU exit hung on it; `test_timer` doesn't run RCU, so it now checks
    that no section is left open. The hrtimers' hard callbacks use the same paired form.
  - **Linux 7.3 warns about some uses the test made,** rightly: work queued on the
    deprecated `system_wq` (`workqueue.c:2333-2336`, `:8224`), a queue made with neither
    `WQ_PERCPU` nor `WQ_UNBOUND` (`:5937-5940`), and a flush once the queues are offline
    (`:4150-4151`). The test uses `system_dfl_wq` and passes the flags. amdgpu's own uses
    of `system_wq` will warn the same way, once, as on Linux.
  - **`struct device` for `workqueue.h:538`** comes on Linux through `alloc_tag.h:13` →
    `cpumask.h` → `bitmap.h:17` (seen with `gcc -H`): the layer's `alloc_tag.h` includes
    `bitmap.h`. **`struct restart_block`** (`hrtimer.h:312`) comes through `sched.h:44`:
    the layer's `sched.h` includes `restart_block.h` there.
  - **A woken task is held by a reference** until woken after the pool lock is dropped
    (`wake_picked`): Linux relies on RCU there, as its tasks are freed after a grace
    period; the layer's are freed at the last reference (`task.c`).
  - No `dump_stack` or `strscpy` in the layer: `process_one_work`'s leak message and
    `__warn_flushing_systemwide_wq` name the function instead, and the worker's
    description is formatted with `scnprintf`.

#### 3.16.4 RCU and SRCU (part 4 design)

**What the ported code asks** (the imported files, 2026-12-06; calls, not mentions. The
`RCU_MISC_CTRL`, `RCU_UC_EVENTS` and `RCU_VIRT_RESET_REQ` names are amdgpu registers, not
RCU):
- **The read side:** `rcu_read_lock`/`rcu_read_unlock` 18 each, `rcu_dereference` 7,
  `rcu_dereference_check` 6, `rcu_dereference_protected` 15, `rcu_access_pointer` 7,
  `rcu_assign_pointer` 6, `RCU_INIT_POINTER` 8, `rcu_replace_pointer` 2, `__rcu` 11.
- **Callbacks:**
  - `call_rcu` 3: `amdgpu_fence.c:925`, `amdgpu_userq_fence.c:343`, `sched_fence.c:135`;
  - `kfree_rcu` 2 (`dma-resv.c:131`, `:248`);
  - `rcu_barrier` 2: at unload (`amdgpu_drv.c:3238-3243`, "flush outstanding call_rcu()
    callbacks"), and in `sched_fence.c:47`.
- **Waiting:** `synchronize_rcu` 1 (`drm_file.c:480`).
- **SRCU:**
  - `DEFINE_STATIC_SRCU` 2 (`drm_drv.c:76`, `drm_bridge.c:246`);
  - `srcu_read_lock`/`srcu_read_unlock`, in `drm_dev_enter`/`drm_dev_exit`
    (`drm_drv.c:454-474`) and the bridge's own pair (`drm_bridge.c:262-282`);
  - `synchronize_srcu` at unplug (`drm_drv.c:491`, `drm_bridge.c:301`).

  No `call_srcu`. `drm_dev_enter` sections may sleep: ioctls run inside them.
- **Later:** `dma-fence.c`, `dma-buf.c`, `sync_file.c`, `lib/xarray.c` and `idr` are built
  into Linux, so they are not in `objects.tsv`. The layer supplies them in later groups,
  and they use RCU too (an `xarray` node is freed with `call_rcu`). This design is for all
  of them; their own uses are counted when they are designed.

**Linux's rules** (`linux-7.3`; `kernel/rcu` and `Documentation/RCU` added to the sparse
checkout, SOURCES.md):
- **The guarantee** (`include/linux/rcupdate.h:802-824`):
  - `synchronize_rcu` returns, and a `call_rcu` callback runs, only after every read
    section that began before has ended;
  - "regions of code with preemption disabled, including regions of code with interrupts
    or softirqs disabled", count as read sections too;
  - callbacks may run beside new read sections.
- **The flavours** (`kernel/rcu/Kconfig`):
  - `TREE_RCU` is the default with SMP (`:8-17`);
  - `PREEMPT_RCU` comes with a preemptible kernel (`:19-30`);
  - `TINY_RCU` only without SMP and without `PREEMPT_RCU` (`:32-39`).

  `rcupdate.h` needs `TREE_RCU` or `TINY_RCU`, or it stops with `#error` (`:266-272`).
- **Without `PREEMPT_RCU`,** `rcu_read_lock` is `preempt_disable` and `rcu_read_unlock` is
  `preempt_enable` (`rcupdate.h:102-127`).
- **Why that is enough** (`Documentation/RCU/whatisRCU.rst:729-768`): blocking in a read
  section is illegal. So a CPU that has switched threads has ended its earlier readers, and
  once every CPU has, all earlier readers have ended. The document's "classic" form runs the
  waiting thread on each CPU in turn.
- **How Linux knows a CPU has left its readers without a context switch:**
  - a per-CPU counter changed by a fully ordered `atomic_add_return` at each transition
    (`include/linux/context_tracking.h:135-138`);
  - read from another CPU with acquire (`context_tracking_state.h:101-105`);
  - snapshotted at the start of a grace period (`kernel/rcu/tree.c:820-835`), and
    "stopped since?" checked against the snapshot (`:312-325`).
- **SRCU's readers** count themselves per CPU: an increment and `smp_mb()` on entry, and
  `smp_mb()` and an increment of a separate "unlocks" counter on exit, which "may well be a
  different CPU" (`kernel/rcu/srcutree.c:771-790`). The writer sums them:
  - all the unlocks, `smp_mb()`, then all the locks, and equal sums mean no reader is left
    on that index (`srcu_readers_active_idx_check`, `:515-600`);
  - a grace period checks the inactive index, flips, then checks the other
    (`srcu_advance_state`, `:1790-1852`; `srcu_flip`, `:1148`).
- **Callbacks run in a softirq,** with bottom halves disabled (`rcu_core_si`,
  `tree.c:2934`; `open_softirq(RCU_SOFTIRQ, …)`, `:4966`; `rcu_do_batch`, `:2573`).
- **`kfree_rcu`:**
  - without `KVFREE_RCU_BATCHED` (`mm/Kconfig:168-171`), `kvfree_call_rcu` is `call_rcu`
    with `kvfree_rcu_cb`, or, with no head, `synchronize_rcu` then `kvfree`
    (`mm/slab_common.c:1326-1342`);
  - `kvfree_rcu_cb` finds the object from its head through SLUB's metadata
    (`mm/slub.c:6756-6773`);
  - the macro passes the object too, and refuses a head 4096 bytes or more into it
    (`rcupdate.h:1117-1135`, `BUILD_BUG_ON` at `:1121`);
  - `struct kvfree_rcu_head` is a plain `rcu_head` then (`include/linux/types.h:260-268`),
    and an `rcu_head` is `next` and `func` (`:254-258`).
- **Why Linux's own core can't be taken:**
  - `tree.c` runs on the scheduler's hooks (`rcu_note_context_switch`, `rcutree.h:21`), the
    tick, context tracking and its softirq;
  - `tiny.c` is for one CPU (`Kconfig:32-39`);
  - `srcutree.c` needs per-CPU allocations, workqueues and `rcu_node` trees for a few
    `drm_dev_enter` calls. Its per-CPU variables would be in sections the layer refuses
    (§3.11).

**What RenkuOS offers** (`renkuos-source` c661e7e8):
- **No RCU.** The FreeBSD compat's network epochs are empty macros
  (`src/libs/compat/freebsd_network/compat/sys/epoch.h:13-15`).
- **A thread with `preemption_disabled` above 0 "stays on its CPU"** and "must not block"
  (`headers/private/kernel/thread_types.h:429-432`). The scheduler defers a reschedule
  meanwhile (`scheduler/scheduler.cpp:517-521`) and logs a thread that blocks anyway
  (`:522-530`). The layer's `preempt_disable` uses it (§3.16.2). So Linux's
  non-preemptible read side holds here.
- **Running a thread on each CPU in turn can't be relied on:**
  - the scheduler honours `Thread::cpumask` (`thread_types.h:235`;
    `scheduler_thread.cpp:65`, `:182`);
  - but a thread that isn't pinned goes into its core's queue, and "with SMT a thread that
    may only use one of them runs on the others, too" (`scheduler.cpp:414-415`);
  - the affinity call refuses kernel-team threads anyway (`thread.cpp:4184-4185`).
- **Calls on every CPU** exist (`call_all_cpus`, `call_all_cpus_sync`,
  `headers/os/drivers/KernelExport.h:231-232`). Linux's expedited form decides in such a
  handler from the preemption count (`kernel/rcu/tree_exp.h:870-885`). But
  `acquire_spinlock` runs pending calls while it spins with interrupts disabled
  (`src/system/kernel/smp.cpp:307`). A handler can then run inside a region with interrupts
  disabled, and the layer's `local_irq_save` leaves no trace to tell it so
  (`layer/src/renku/lock.cpp`, `renku_local_irq_save`).
- **The scheduler's listeners** see every context switch (`scheduler.cpp:457-459`). They are
  rejected: a private interface, run on every switch of the whole system while the driver is
  loaded, and an idle CPU doesn't switch at all.
- `smp_get_num_cpus` (`headers/private/kernel/smp.h:67`, `smp.cpp:1405-1408`),
  `smp_get_current_cpu` (`smp.cpp:1412-1415`), `SMP_MAX_CPUS` 64.
- x86-64 kernel code lies from `KERNEL_BASE`, `0xffffff0000000000`
  (`headers/private/kernel/arch/x86/arch_kernel.h:37`).

**The design:**
- **Configuration:**
  - `TREE_RCU` on, for `rcutree.h`'s declarations; `PREEMPT_RCU` and `TINY_RCU` off;
  - `KVFREE_RCU_BATCHED` off;
  - off: `RCU_LAZY`, `RCU_STRICT_GRACE_PERIOD`, `TASKS_RCU` and its kin, `PROVE_RCU`,
    `DEBUG_OBJECTS_RCU_HEAD`, `RCU_NOCB_CPU`, `RCU_STALL_COMMON`, `NO_HZ_FULL`,
    `PREEMPT_RT`;
  - each with its reason, checked against Linux's Kconfig when the rows are written.

  `rcupdate.h`, `rcutree.h`, `rculist.h` and `rcupdate_wait.h` are taken as Linux's.
  `srcu.h` is the layer's own (below).
- **Atomic sections, counted per CPU.** Every region that Linux counts as a read section
  is entered through the layer:
  - `preempt_disable`, and so `rcu_read_lock`;
  - the layer's spinlocks;
  - `local_irq_save`;
  - the interrupt handler's entry;
  - the timer and RCU callback marks.

  Each counts in and out on a per-CPU record of two atomics, `depth` and `exits`
  (`SMP_MAX_CPUS` entries, 64-byte aligned):
  - in: once the thread can no longer move (preemption counted or interrupts disabled), a
    fully ordered `atomic_inc_return(depth)`;
  - out: `atomic_dec_return(depth)`, and at 0 a fully ordered increment of `exits`.

  An interrupt between the two leaves both balanced. This is Linux's own technique for
  CPUs that leave RCU without switching (`context_tracking.h:135-138`, `tree.c:312-325`),
  turned round: the counter is raised while the CPU is in a section, not while it is out
  of RCU.
  - The CPU of the outermost `preempt_disable` is kept in the task, and its
    `preempt_enable` counts out there. A thread that blocks inside, against the rule, comes
    back elsewhere: that is warned about, and the right CPU is counted out.
  - The cost is two locked operations per section. SRCU's readers pay one increment and one
    `smp_mb()` each way (`srcutree.c:771-790`).
- **A grace period** (`synchronize_rcu`):
  - Only where the thread may block; elsewhere a warning, as Linux's `might_sleep`.
  - `smp_mb()`, then for each CPU below `smp_get_num_cpus()`: `exits` with acquire, then
    `depth` with acquire. A CPU at depth 0 is done. For any other, the grace period waits
    for its `exits` to differ from the value read.
  - The order matters. `exits` read first means a CPU that leaves and re-enters between the
    two reads is seen as done, rightly. The other order would miss that exit and wait for
    another.
  - It waits by checking again: briefly busy, then a jiffy's sleep each round, as readers
    are short. It ends with `smp_mb()`.
  - Uncertain means waiting: a CPU is never counted done unless a counter says so.
- **Callbacks** (`call_rcu`, `kfree_rcu`, `rcu_barrier`):
  - `call_rcu` may be called in any context, an interrupt handler included. It adds the
    head to one FIFO list under a layer spinlock, and wakes the layer's RCU thread
    ("amdgpu rcu", a kthread at normal priority).
  - The thread takes the whole list, runs a grace period, then calls each callback with the
    soft callback mark and preemption disabled, as a softirq would (`tree.c:2934`). A
    preemption leak is warned about and repaired, as for timers. Callbacks added meanwhile
    wait for the next round.
  - `kvfree_call_rcu`:
    - with a head, as Linux's unbatched form, but the object is found without slab
      metadata: the head's offset in the object, below 4096 by Linux's own check
      (`rcupdate.h:1121`), is kept in the head's `func`;
    - the thread treats a `func` below 4096 as such an offset, and `kvfree`s the object.
      No function can lie there (`KERNEL_BASE`), and `call_rcu` warns about a function
      pointer below 4096;
    - with no head, Linux's lines unchanged (`slab_common.c:1336-1339`).
  - `rcu_barrier` adds a callback that completes a completion, and waits for it. The list
    is FIFO, so every callback added before has run.
  - At the layer's exit: `rcu_barrier`, then the thread is stopped. A callback added after
    that is a warning.
- **SRCU, the layer's own `srcu.h`,** on `srcutree.c`'s algorithm:
  - an index and, per CPU, lock and unlock counts for each of the two indices, in the
    `srcu_struct` itself (`DEFINE_STATIC_SRCU` defines it statically: no per-CPU section);
  - readers as `__srcu_read_lock`/`__srcu_read_unlock` (`srcutree.c:771-790`), which may
    sleep and move CPUs;
  - `synchronize_srcu` under the struct's mutex: wait for the inactive index to drain, flip,
    then wait for the other (`:1790-1852`), each check as `:515-600`. It sleeps between
    checks, since readers may sleep (ioctls in `drm_dev_enter`).
- **The bridge** gains no thread interface: the counters live beside the entries they count
  (`lock.cpp`, the preemption calls), and the RCU thread is a layer kthread (§3.16.3).

**What a hostile program could do:** in M1 no program reaches this. From M2:
- **A grace period that ends early is a use after free.** Fences are reached under
  `rcu_read_lock` and freed by `call_rcu` (`amdgpu_fence.c:925`), and a program can wait on
  them (`drm_syncobj`). So the detection errs only towards waiting, and the tests plant
  each way of ending early.
- **A reader that blocks** stalls grace periods. Callbacks then pile up, which means
  memory. Linux's build warns after 21 s (`RCU_CPU_STALL_TIMEOUT`); the layer warns once
  per stall, naming the CPU. The layer already refuses to block in its atomic sections
  (§3.16.2), so only a bug can cause one.
- **Programs can make many callbacks** (fence churn). A round takes about a jiffy, and the
  memory held is what was freed during it.
- **Unload** waits for every callback (`rcu_barrier`, at `amdgpu_drv.c:3243` and at the
  layer's exit), so no callback runs after the code is gone.

**Tests (host):** the harness gives each thread a CPU number while it is in an atomic
section, as RenkuOS keeps it there:
- a grace period waits for a reader in each kind of section, and not for one that began
  after it;
- a CPU that leaves and re-enters between the two reads;
- a blocking reader: warned about, counted out on the right CPU;
- callbacks in order, from the interrupt handler too; `rcu_barrier`;
- `kfree_rcu` with and without a head, the heap back where it was;
- SRCU: `synchronize_srcu` waits for a sleeping reader that moved CPUs, not for one after
  the flip;
- a stress test: readers follow a pointer that a writer replaces and frees with `call_rcu`.
  The harness poisons freed memory, and readers check they never see the poison.

Planted bugs for each rule above.

**As built** (2026-12-06):
- **Linux's code, unchanged:**
  - taken headers (`config/taken-headers.tsv`): `rcupdate.h`, `rcutree.h`, `rculist.h`,
    `rcupdate_wait.h`, and `context_tracking_irq.h`, which `rcupdate.h` includes; with
    `CONTEXT_TRACKING_IDLE` off it declares only empty inlines (`:12-19`);
  - in `layer/src/linux/rcu.c`, one marked block: `kvfree_call_rcu`'s headless lines
    (`mm/slab_common.c:1336-1339`). The file is GPL-2.0, with the credits of
    `slab_common.c` and `srcutree.c`, whose algorithm the SRCU part follows.
- **Configuration** (`config/port-config.tsv`): `TREE_RCU` on; off: `PREEMPT_RCU`,
  `TINY_RCU`, `RCU_NOCB_CPU`, `RCU_LAZY`, `RCU_STRICT_GRACE_PERIOD`, `TASKS_RCU`,
  `TASKS_RUDE_RCU`, `TASKS_RCU_GENERIC`, `PROVE_RCU`, `PROVE_RCU_LIST`,
  `DEBUG_OBJECTS_RCU_HEAD`, `DEBUG_LOCK_ALLOC`, `NO_HZ_FULL`, `PREEMPT_RT`,
  `GENERIC_ENTRY`, `VIRT_XFER_TO_GUEST_WORK`, `ARCH_WEAK_RELEASE_ACQUIRE`. Each row cites
  its Kconfig. Two depart from what Linux's Kconfig would give, and the rows say so:
  - `RCU_STALL_COMMON` is `def_bool TREE_RCU` (`kernel/rcu/Kconfig:167-168`). It is off
    here: the stall code it enables is `tree.c`'s, which isn't built, and the layer warns
    of a stall itself;
  - `CONTEXT_TRACKING_IDLE`, which `TREE_RCU` selects (`kernel/rcu/Kconfig:12`), is off:
    the layer has no context tracking. Its counter is what the layer's sections replace.
- **Two small headers of the layer's own**, which `rcupdate.h` needs:
  - `asm/processor.h` includes only `asm/vdso/processor.h`, the part of x86's
    (`arch/x86/include/asm/processor.h:29`) that is used: `cpu_relax`;
  - `linux/bottom_half.h`: `local_bh_disable`/`enable` are `preempt_disable`/`enable`.
    `rcu_read_lock_bh` is `local_bh_disable` (`rcupdate.h:899-923`), and such a region
    counts as a reader (`:445-448`), so it has to be a counted section. The layer has no
    softirqs, so nothing more is blocked.
- **The layer's own:**
  - `layer/src/linux/sections.c` and `renku/sections.h`: the per-CPU `depth` and `exits`;
  - `preempt.h`, `spinlock.h` and `irqflags.h` count in and out; `task.c` counts the
    interrupt handler's entry;
  - `rcu.c`: the grace period, the callback list and thread, `call_rcu`,
    `kvfree_call_rcu`, `rcu_barrier`, and SRCU;
  - `srcu.h`;
  - the bridge's `renku_cpu_count` (`smp_get_num_cpus`), and `renku_rcu_init` and
    `renku_rcu_exit`, called after `renku_timer_init` and before `renku_timer_exit`.
    Contrary to the design's last point, the bridge did gain these: the CPU count is
    RenkuOS's, and the start and stop are the add-on's order. The counters do live on the
    Linux side, beside the entries they count.
- **Changed from the design while building:**
  - **The callback marks are not counted on their own.** Both the timer's and RCU's are
    set only with preemption already disabled (`timer.c`, `call_timer_fn`; `rcu.c`,
    `invoke`), which is counted. A second count would only add cost.
  - **The CPU of a preemption section is kept per CPU, not in the task.** Each CPU has four
    slots of (thread id + 1, nesting). The interrupt handler runs under the interrupted
    thread's id, and the task is reached through a lookup, so a per-CPU slot is both
    cheaper and right in the handler. A thread that comes back elsewhere finds its slot by
    scanning the other CPUs, and counts out there, with a warning. More than four threads
    away at once on one CPU is warned about; the section then counts out where it ends.
  - **A race in claiming the slot** was found in review before any test: an interrupt
    between finding no slot and claiming one could, in the handler, claim the same slot.
    `renku_section_preempt_in` and `_out` now run with interrupts disabled (the bridge's
    `renku_local_irq_save`, which doesn't count), and count in before claiming.
  - **A depth below 0** is repaired, and warned about once: it can only be a layer bug, and
    left there it would make a later section on that CPU invisible. The repair moves
    `exits` too. The first version didn't, and a planted bug showed why it must: a grace
    period that had read the −1 waited for an exit that never came, and RCU stopped.
    Back at 0 the CPU is outside by its counts, and once the counts are wrong, stalling
    every later grace period adds no safety.
  - **The timer thread's preemption-leak repair** now uses the counted
    `preempt_enable`/`preempt_disable`, so it keeps the sections balanced.
  - **`kvfree_call_rcu` refuses a head 4096 bytes or more into the object** with a
    warning, leaking it, rather than queue a `func` that would be read as a function. The
    macro refuses that at build time (`rcupdate.h:1121`); a direct call could still pass
    it.
- **The harness** now models CPUs: a thread takes a free CPU number when it first asks
  while interrupts or preemption are disabled, and gives it back once both are enabled
  again. So concurrent sections are on different CPUs, as on RenkuOS, and a thread's next
  section may be on another. `ht_cpu_move` moves a thread that holds one, for the reader
  that blocks. `renku_cpu_count` is 64 there.
- **Cost:** two fully ordered atomic operations per section, and for `preempt_disable` a
  short scan of four slots with interrupts disabled. Not measured: the only timed host
  test, `test_ww_mutex`'s stress (`test_ww_mutex.c:709`), ran 42 million checks with
  counting against about 45 million before, but its count moves with the host's load, so
  that is no measurement. To measure on the hardware (§11).

#### 3.16.5 rw semaphores, `rwlock_t`, seqlocks and rate limits (part 5 design)

**What the ported code asks** (the imported files, 2026-12-06; calls, not mentions):
- **rw semaphores:** two locks.
  - `adev->reset_domain->sem` (`amdgpu_reset.h:140`, `init_rwsem` at `amdgpu_reset.c:299`).
    The reset takes it for writing (`amdgpu_reset.c:307`, `:314`). Everything that must not
    run during a reset takes it for reading: `down_read` 11, `down_read_trylock` 25,
    `up_read` 36. The debug file takes `down_write_killable` and `down_read_killable`
    (`amdgpu_debugfs.c:1782`, `:2045`).
  - **The trylocks are where it is hard.** Some sit on register access, but only under
    SR-IOV (`amdgpu_device_rreg`, `amdgpu_reg_access.c:372-374`). Others are on every
    card's paths: the TLB flush (`amdgpu_gmc.c:728`, `:790`), `amdgpu_gfx.c:1681`, `:2431`
    and `amdgpu_kms.c:1664`. Linux allows a read trylock where sleeping is not allowed:
    it only disables preemption (`kernel/locking/rwsem.c:1317-1336`).
  - `pool_shrink_rwsem` in TTM's pool (`ttm_pool.c:149`, `DECLARE_RWSEM`): read
    around the shrink (`:461`, `:471`), and a write lock taken and dropped at once
    (`:1268-1269`) to wait for a shrink in progress.
- **`rwlock_t`,** a spinning reader-writer lock: drm's offset manager (`mgr->vm_lock`,
  `drm_vma_manager.c:89`) and each node's list of allowed files (`node->vm_lock`,
  `drm_vma_manager.h:152`). `read_lock` is taken for every mmap lookup
  (`drm_vma_offset_lock_lookup`, `drm_vma_manager.h:124`); `write_lock` when an object's
  offset is added or removed, or a file is allowed (`drm_vma_manager.c:207-289`, `:364`).
  No design had covered it.
- **Seqlocks:** one, `drm_vblank`'s `seqlock` (`drm_vblank.c:569`): written under the vblank
  lock (`:201-204`), read in `drm_vblank_count_and_time` (`:978-981`). `drm_vblank.h:27`
  includes `seqlock.h`, which stops two display files in the census (§7).
- **Rate limits:** `__ratelimit` 15, `DEFINE_RATELIMIT_STATE` 6, `ratelimit_state_init` 4,
  `ratelimit_set_flags` 4, `printk_ratelimit` 25, and 86 `*_ratelimited` macros (`pr_`,
  `dev_`, DRM's). Each comes down to `___ratelimit` (`lib/ratelimit.c`).

**RenkuOS's locks, and what they can't do** (`renkuos-source` at `c661e7e8`):
- **`rw_lock`** (`headers/private/kernel/lock.h:49-65`, `src/system/kernel/locks/lock.cpp`):
  - **no trylock.** The header declares lock, lock with timeout, and unlock only
    (`lock.h:136-168`). A zero timeout would still enqueue and block
    (`lock.cpp:640-661`);
  - **every slow path panics with interrupts disabled** on a `KDEBUG` kernel
    (`lock.cpp:538-542`, `:599-603`, `:744-748`). The layer's spinlocks disable interrupts
    (§3.7), and amdgpu takes `down_read_trylock` under them;
  - **waits can't be interrupted** (`thread_block`, `:331`), so `down_*_killable` would
    have nothing to return.

  FreeBSD and OpenBSD map rw semaphores onto their own sleeping rw locks, which have a
  try form: `sx_try_slock` (`freebsd-src-15.1.0/sys/compat/linuxkpi/common/include/linux/rwsem.h:46`)
  and `rw_enter(..., RW_READ | RW_NOSLEEP)` (`openbsd-src/sys/dev/pci/drm/include/linux/rwsem.h:7`).
  RenkuOS's has none, so it can't be used the same way.
- **`rw_spinlock`,** exported to drivers (`headers/os/drivers/KernelExport.h:51-58`,
  `:157-162`):
  - readers add 1, and a writer sets bit 31 only when the word is 0 (`smp.h:116-159`);
  - its loops serve other CPUs' interrupts while they spin (`smp.cpp:397`, `:500`);
  - a writer has no priority. It waits for the word to be 0 (`smp.cpp:390`), and readers
    enter whenever no writer holds the lock (`:470`). Linux's queued rwlock makes
    readers outside interrupts wait behind a waiting writer (`kernel/locking/qrwlock.c:26-52`);
  - a waiting writer panics after 100,000,000 turns of its loop (`smp.cpp:68`, `:391`);
  - with `DEBUG_SPINLOCKS`, which a `KDEBUG_LEVEL` 2 kernel has
    (`build/config_headers/kernel_debug_config.h:89`), a read lock taken with interrupts
    enabled panics (`smp.cpp:467-471`), and so does a second one on a one-CPU machine
    (`:473-476`).
- **`seqlock`,** exported too (`KernelExport.h:60-69`, `:164-168`): a spinlock and a
  count, as Linux's `seqlock_t` is (`include/linux/seqlock_types.h:84-91`).

**Design:**
- **rw semaphores: Linux's `kernel/locking/rwsem.c`, in marked blocks,** on the layer's
  `schedule` and `wake_up_process` (§3.16.2). This is the same choice as for wait queues
  and completions: Linux's algorithm, so its rules hold exactly:
  - read trylock without sleeping;
  - a writer that has waited 4 ms (`RWSEM_WAIT_TIMEOUT`, `rwsem.c:357`) gets the lock
    handed over, so readers can't starve it;
  - killable waits;
  - `up_read` from another thread.

  `rwsem.h` is taken unchanged. Configuration:
  - `RWSEM_SPIN_ON_OWNER` off (on in Linux's build). Spinning on the owner reads whether
    it is running on a CPU (`owner_on_cpu`), which the layer's tasks don't know; without
    it Linux's own empty forms are used (`rwsem.c:968-986`). Only speed is lost;
  - `DEBUG_RWSEMS` off, as in Linux's build;
  - `DETECT_HUNG_TASK_BLOCKER` off, as `DETECT_HUNG_TASK` is in Linux's build;
  - `PREEMPT_RT` off;
  - lock-event counting (`kernel/locking/lock_events.h:53-57`) and the `lock`
    tracepoints (`include/trace/events/lock.h`) empty, as part 3's
    (`tracepoint.h:443-447`).

  It needs:
  - **Linux's `wake_q`:** `sched/wake_q.h` taken unchanged, the functions as a marked
    block (`kernel/sched/core.c:1101-1186`), and a `wake_q` field in the layer's task
    (Linux's, `include/linux/sched.h:813-815`, `:1251`);
  - **`schedule_preempt_disabled`** (`core.c:7430-7435`). The layer's `preempt_enable`
    stands for `sched_preempt_enable_no_resched`: a switch it may make is the one
    `schedule` would make next anyway;
  - **`rt_or_dl_task`:** a waiting real-time writer asks for the handoff at once
    (`rwsem.c:656-658`). The two functions come as marked blocks of
    `include/linux/sched/rt.h` (`:14-17`, `:33-36`). The layer's task gains Linux's `prio`:
    - `DEFAULT_PRIO` for every task;
    - `sched_set_fifo` gives Linux's `MAX_RT_PRIO - 1 - MAX_RT_PRIO / 2`, from its own
      priority (`kernel/sched/syscalls.c:812-816`) and `__normal_prio` (`:25-26`).
- **`rwlock_t`: RenkuOS's `rw_spinlock`,** as `spinlock_t` is RenkuOS's spinlock (§3.7):
  - every form disables interrupts and enters the same per-CPU count and RCU section;
  - a writer uses `acquire_write_spinlock`, a reader `acquire_read_spinlock`;
  - the static initialiser is zeros, which is RenkuOS's (`KernelExport.h:55`);
  - `rwlock_is_contended` is 0, Linux's own answer for a lock that can't tell
    (`include/linux/rwlock.h:131`);
  - the API is Linux's (`rwlock.h:62-125`), with the guards of `spinlock.h:658-697`.

  **Not taken: Linux's writer priority.** Adding it would mean spinning, with interrupts
  disabled, on a "writer waiting" mark of the layer's own. RenkuOS's loops serve other
  CPUs' interrupts while they spin, but the function they call is static
  (`process_all_pending_ici`, `smp.cpp:249-254`), so the layer's loop couldn't. A CPU
  that never answers another's call stops that CPU too.

  **What is left is a risk to measure, not a known fault:** many threads that mmap at
  once could keep the offset manager's read count above 0, so that a writer waits. For
  RenkuOS to panic, the count must never fall to 0 for 100,000,000 turns. Each read
  section is one tree lookup inside a whole mmap call (`drm_vma_offset_lookup_locked`, `drm_vma_manager.c:141-176`).
  *Not measured:* a stress test with programs that mmap, in M2 (§11).
- **Seqlocks: Linux's `seqlock.h` and `seqlock_types.h`, unchanged.** On the layer,
  `seqlock_t` is a RenkuOS spinlock and a counter, the same as RenkuOS's `seqlock`.
  Linux's header also gives the `seqcount_*` forms that other Linux headers name, with
  Linux's own barriers.
- **Rate limits: `lib/ratelimit.c` and `ratelimit.h`, unchanged** (§3.10 had planned
  this). They need three things from `kernel/printk/printk.c`:
  - `_printk_deferred`;
  - `vprintk_deferred`;
  - `__printk_ratelimit` with `printk_ratelimit_state`, as a marked block (`:4733-4745`).

  Linux's deferred printk only puts console output off till later, because its caller
  may hold scheduler locks (`printk.c:2446-2451`). The layer's printk never wakes a thread
  (§3.10), so the deferred forms are its `vprintk`.

  The layer's own limit on messages from program threads (§3.10) stays. It counts after
  Linux's limit at each call site.
- **`lockdep.h`** gains Linux's forms without `LOCK_STAT` (`include/linux/lockdep.h:465-476`)
  and the acquire and release wrappers (`:510-543`), all empty.

**What a hostile program could do:** in M1 no program reaches these. From M2:
- **The reset lock:** every ioctl that touches the hardware reads it. If readers could
  starve the writer, a program could hold off a GPU reset for good. Linux's handoff, which
  the layer keeps, prevents that.
- **A program's thread waiting in `down_*_killable`** leaves when the thread is killed:
  the layer's signal check (§3.16.2).
- **`rwlock_t`:** the writer starvation above.
- **Messages:** every `*_ratelimited` message a program can cause is limited per call site
  as in Linux, and then by the layer's own limit for program threads (§3.10).

**Tests (host), the lighter way:**
- **rw semaphores:**
  - readers share, a writer excludes;
  - `down_read_trylock` fails while a writer holds or waits, and works with interrupts
    disabled;
  - a writer gets in while readers keep coming (the handoff);
  - a killable writer that is interrupted returns `-EINTR`, and the lock still works
    (a failure path);
  - `up_read` on another thread;
  - `DECLARE_RWSEM`'s static form.
- **`rwlock_t`:**
  - readers share, a writer excludes;
  - interrupts are disabled while it is held;
  - no CPU is left inside a section after release, so RCU isn't stopped.
- **Seqlocks:** a reader that overlaps a write retries, and never sees half a write.
- **Rate limits:** the burst, then suppression, then the "callbacks suppressed" line
  after the interval; `printk_ratelimit`.

Planted bugs only for the locking rules: a read trylock that ignores a writer, a write
`rwlock_t` that doesn't exclude, an `rwlock_t` section left open, a `wake_q` reference
not dropped, and a rate limit that doesn't limit.

**As built** (2026-12-07):
- **Linux's, unchanged:**
  - taken headers (`config/taken-headers.tsv`): `rwsem.h`, `sched/wake_q.h`, `hung_task.h`,
    `seqlock_types.h`, `seqlock.h` and `ratelimit.h`;
  - `lib/ratelimit.c`, in the import's list of built-in objects;
  - `layer/src/linux/rwsem.c`, made by `tools/expand-linux-blocks.py`. It holds seven
    marked blocks: `rwsem.c:33-33`, `:35-1565` and `:1566-1701`; `lock_events.h:55-57`;
    `sched/rt.h:14-17` and `:28-36`; and `trace/events/lock.h:10-16`. The `PREEMPT_RT` half
    of the file stays as Linux's lines, which the configuration leaves out;
  - in `sched.c`, the wake queue functions (`core.c:1101-1186`);
  - in `printk.c`, `__printk_ratelimit` (`printk.c:4733-4745`);
  - in `lockdep.h`, three blocks (`lockdep.h:467-474`, `:497`, `:500-542`);
  - in `preempt.h`, the `preempt` guards (`preempt.h:496-497`).

  `tools/check-linux-blocks.py` finds every block identical.
- **Configuration** (`config/port-config.tsv`):
  - from the design: `RWSEM_SPIN_ON_OWNER` off (on in Linux's build), `DEBUG_RWSEMS` and
    `DETECT_HUNG_TASK_BLOCKER` off;
  - four rows that `seqlock.h:1262-1263` needs, for a workaround for GCC 8:
    `CC_IS_GCC` on; `GCC_VERSION` 130300, RenkuOS's GCC 13.3 (Linux's build had GCC 14.2,
    140200); `KASAN` and `UBSAN_ALIGNMENT` off.
- **The layer's own:**
  - `rwlock_types.h` and `rwlock.h`;
  - the bridge's `renku_rw_lock`, `renku_rw_unlock` and `renku_rw_trylock`, in `lock.cpp`,
    which passed the host syntax check only;
  - `prio` and `wake_q` in the task. `prio` is set wherever a task is made (`task.c`),
    and by `sched_set_fifo`;
  - `schedule_preempt_disabled`, `_printk_deferred` and `vprintk_deferred`.
- **Found while building:**
  - **Headers:**
    - Linux's `sched.h` includes `preempt.h` and `spinlock.h` (`:15`, `:38`), and
      `wake_q.h` relies on that (`:71-96`). The layer's `sched.h` included only
      `spinlock_types.h`; it now includes both.
    - The layer's `spinlock.h` now includes `lockdep.h`, as Linux's does (`:64`), and has
      the `raw_spinlock_init` and `spinlock_init` guards (`:606`, `:654`) that
      `__init_rwsem` uses.
  - **A name clash:** `lockdep.h`'s empty `lock_acquired` macro (`:468`) collided with a
    static function of the layer's `ww_mutex.c`. The function now has Linux's own name,
    `ww_mutex_lock_acquired` (`kernel/locking/ww_mutex.h:216`).
  - **A block one line short, again:** the wake queue block was first marked `:1101-1185`.
    `wake_up_q` ends at `:1186`. The compiler caught it; `check-linux-blocks.py` didn't,
    since the lines that were there match. This is the second time (§3.16.2's
    `cond_resched`).
  - **Tests link the rate limit:** `printk.o` now calls `___ratelimit`, so every host test
    links `ratelimit.o`, and `clock.o` for its jiffies.

**Results** (2026-12-07): the host tests pass (§9, "rw semaphores…"), and so do the six new
planted bugs. On the VM, the layer builds, both sides; it links as a kernel add-on, and the
census rises to 15 files (§7). Nothing of this part has run on RenkuOS or the card.

### 3.17 Per-CPU variables, the radix tree, xarray and idr (part 1 design)

The rest of group 1 (§3.12). After `kgdb.h` (§7), `xarray.h` stops the most files after the
device model: 154 in the host census, 148 on the VM.

**What the ported code uses** (the dev tree's `linux/drivers` and `include/drm`,
2026-12-07):
- **xarray:** `xa_for_each` 30, `xa_lock` 18, `xa_load` 13, `xa_alloc` 10, `xa_init` 9,
  `xa_erase` 9, `xa_destroy` 9, `xa_store` 5, `__xa_*` 5, and one each of `xa_insert`,
  `xa_cmpxchg`, `xa_find` and `XA_STATE`.
- **idr and ida:** `idr_alloc` 11, `idr_remove` 11, `idr_destroy` 11, `idr_for_each` 10,
  `idr_init` 8, `idr_find` 7, `idr_replace` 7; `ida_*` 13. `idr_preload` once, on the GEM
  handle path (`drm_gem.c:495-501`).
- **The radix tree, directly:** amdgpu's RAS code (`ras/core/ras_umc.c:131-148`,
  `:479-487`; `ras/core/log_ring.c:88-155`, `:276`).

**Linux's, unchanged:** `xarray.h`, `idr.h`, `radix-tree.h`, `lib/xarray.c`
(GPL-2.0+), `lib/idr.c` (GPL-2.0-only), `lib/radix-tree.c` (GPL-2.0-or-later) and its
private `lib/radix-tree.h`, as built-in objects like `lib/ratelimit.c`. Neither BSD can be
followed here: both write their own idr and xarray
(`openbsd-src/sys/dev/pci/drm/drm_linux.c:808`, `:1046`;
`freebsd-src-15.1.0/sys/compat/linuxkpi/common/include/linux/idr.h:79`). Linux's need four
things the layer doesn't have yet, designed below:
1. per-CPU variables: `radix_tree_preloads` (`radix-tree.c:62-65`);
2. `local_lock`, which guards them (`radix-tree.c:334`, `:383`, `:1472`);
3. a `kmem_cache` with a constructor (`radix-tree.c:1601-1604`);
4. a CPU-hotplug callback (`radix-tree.c:1605-1607`).

And `radix_tree_init` (`radix-tree.c:1594`), which Linux runs at boot, is run at the
layer's start.

**1. Per-CPU variables: Linux's generic scheme, on a section of the add-on's own.**
- **Linux:** a per-CPU variable is defined once, in the section `PER_CPU_BASE_SECTION`
  (`percpu-defs.h:47-48`, `:97-98`); at boot each CPU gets a copy of the section, and
  `per_cpu_ptr(ptr, cpu)` adds `__per_cpu_offset[cpu]` to the variable's address
  (`percpu-defs.h:229-235`; `asm-generic/percpu.h`, `per_cpu_offset`). `this_cpu_ptr` adds
  the current CPU's (`percpu-defs.h:245-251`). x86 reaches its copy through `%gs`
  (`arch/x86/include/asm/percpu.h`), which RenkuOS keeps for its own per-CPU data (the
  layer's `asm/percpu_types.h`).
- **The BSDs have none.** OpenBSD changes `dc_fpu.c`'s per-CPU counter into one atomic
  counter (`openbsd-src/sys/dev/pci/drm/amd/display/amdgpu_dm/dc_fpu.c:43-49`).
- **The layer:** Linux's `percpu-defs.h` and `asm-generic/percpu.h`, unchanged; its own
  `asm/percpu.h` names the section `renku_percpu` (`PER_CPU_BASE_SECTION`, which
  `asm-generic/percpu.h` leaves to the architecture) and includes the generic header,
  without x86's `%gs` operations. As the name is a C identifier, the linker gives its
  bounds, `__start_renku_percpu` and `__stop_renku_percpu`. At its start the layer copies
  the section once per CPU that RenkuOS runs (`renku_cpu_count`) and sets
  `__per_cpu_offset`: Linux's `setup_per_cpu_areas` (`HAVE_SETUP_PER_CPU_AREA`, on in
  Linux's x86 build too). Each copy starts at the same offset within a page as the
  section, so every variable keeps its alignment up to a page. The section itself stays
  as the template, unused afterwards, as Linux's.
- **Refused:** Linux's other per-CPU sections append a suffix (`..shared_aligned`,
  `..read_mostly`, `..page_aligned`; `percpu-defs.h`), which is no longer a C identifier,
  so it would get no bounds and its variables no copies. `renku_percpu..*` joins the
  refused sections (`config/refused-sections.tsv`), with `.data..percpu`. No ported code
  uses one.
- **The CPU number:** `raw_smp_processor_id` is `renku_current_cpu` (RenkuOS's
  `smp_get_current_cpu`), in the layer's own `smp.h`, which has only that,
  `smp_processor_id` (Linux's without `DEBUG_PREEMPT`, `smp.h:122-123`, `:147`),
  `get_cpu` and `put_cpu` (`:296-297`). Linux's `smp.h` brings `cpumask.h`, and no ported
  file uses a CPU mask. The current CPU stays the same while preemption is disabled (§3.16.2,
  `preempt.h`), which `this_cpu_ptr` requires, as in Linux.
- *Not checked until the VM build:* that the add-on's link defines the two bounds, and
  that RenkuOS's loader relocates them. *Not until hardware:* that it loads.

**2. `local_lock`: Linux's, unchanged.** Without `PREEMPT_RT` a local lock is
`preempt_disable` and lockdep hooks that are empty without `DEBUG_LOCK_ALLOC`
(`local_lock_internal.h:12-20`, `:69-76`, `:124-129`, `:198-203`). Both options are off.

**3. A `kmem_cache` with a constructor.** §3.13 refused constructors because no ported cache
had one; `radix_tree_node_cachep` has (`radix-tree.c:1601-1604`).
- **Linux** runs the constructor when an object is first made in a new slab
  (`mm/slub.c:2795-2803`), not at each allocation. A freed object goes back as it is, so
  code must free objects in their constructed state: the radix tree frees only zeroed
  nodes (`radix_tree_node_rcu_free`, `radix-tree.c:290-302`). `__GFP_ZERO` with a constructor is a bug, warned once
  (`slub.c:3509`), and neither zeroing at allocation nor at free applies to such a cache
  (`mm/slab.h:903-922`).
- **The layer** runs the constructor at every `kmem_cache_alloc`, on the zeroed block
  (§3.13). An object is then always as the constructor leaves it, one of the states Linux
  allows, as long as a cache isn't `SLAB_TYPESAFE_BY_RCU`, which stays refused. It warns
  once for `__GFP_ZERO`, as Linux does.
- **`kmem_cache_alloc_lru`:** the `lru` argument reaches only the memory cgroup hook
  (`slub.c:5018-5035`, `:2500-2517`), and `MEMCG` is off (Linux's build too). It is
  `kmem_cache_alloc`.
- **`SLAB_PANIC`:** Linux panics if the cache can't be made (`mm/slab_common.c:397`). The
  layer doesn't panic RenkuOS for an add-on: it warns and returns `NULL`, and the layer's
  start checks `radix_tree_node_cachep`, the only cache made with it, and fails the load.
  The failure is still caught, only reported as a load error instead of a panic.
- `SLAB_RECLAIM_ACCOUNT` only groups pages by mobility (`slab.h:233-240`): nothing to do.

**4. CPU hotplug.** RenkuOS doesn't take a CPU away. Disabling one
(`_user_set_cpu_enabled`, `cpu.cpp:441-498`; `scheduler_set_cpu_enabled`,
`scheduler.cpp:605-633`) stops scheduling on it, but it stays counted
(`smp_get_num_cpus`) and can come back. So Linux's teardown at a CPU's death has no moment
to run while the add-on is loaded. The layer takes Linux's `cpuhotplug.h` unchanged; its
`__cpuhp_setup_state` (`cpuhotplug.h:249-251`) records the callbacks, with Linux's checks
(`-EINVAL` for a state out of range or no name, `kernel/cpu.c:2250-2255`, `:2479-2480`;
`-EBUSY` for a state taken, `:2314-2315`). It takes only the PREPARE section, whose
callbacks Linux runs on a control CPU (`cpuhotplug.h:30-38`), as the layer's exit can.
STARTING and ONLINE callbacks run on the hotplugged CPU itself; those states, the dynamic
ones, multiple instances and running the startup callbacks at once (`invoke`) are
refused with a warning: no ported code asks for any of them. At the layer's exit it runs
each recorded teardown for each CPU, highest state first (`cpuhotplug.h:21-25`), as if
every CPU went away, so `radix_tree_cpu_dead` frees each CPU's preloaded nodes
(`radix-tree.c:1578-1592`) and the add-on leaves nothing behind. A disabled CPU keeps its
preloads until then: at most `RADIX_TREE_PRELOAD_SIZE` nodes, 21 with 64-bit indices
(`radix-tree.c:48`).

**Configuration** (rows, Linux's build values from `build-m1/.config`):
`HAVE_SETUP_PER_CPU_AREA` on (the layer's), `XARRAY_MULTI` on, `DEBUG_PREEMPT` and
`AMD_MEM_ENCRYPT` off as in Linux's build, `HOTPLUG_CORE_SYNC_DEAD` off (on in Linux's;
RenkuOS takes no CPU away), `ARCH_MODULE_NEEDS_WEAK_PER_CPU` off (x86 doesn't select it).
`xarray.h` includes `sched/mm.h`, of which xarray and idr use only `might_alloc`; the
layer's `sched/mm.h` has that, as Linux's (`sched/mm.h:314-323`), and nothing else.

**Threats** (AGENTS.md §9): programs reach the radix tree, xarray and idr only through
amdgpu's and DRM's own code, which keeps its checks: GEM handles (`drm_gem.c:495-501`),
contexts and the rest. The layer's part is memory.
- A handle is allocated with `GFP_NOWAIT` under the file's table lock, after
  `idr_preload`. Linux tries the cache before the preloads (`radix-tree.c:245-262`). On the
  layer that allocation, with interrupts disabled under a layer spinlock, comes from the
  atomic reserve (§3.13). A program making handles in a loop takes reserve blocks; a full
  reserve's failure is silent (`__GFP_NOWARN`, `slab.c` `kmalloc_failed`) and the preload
  answers; the reserve refills at the next blocking `kmalloc`, which handle creation
  makes. So the program can't make allocation fail, but it can lower the reserve that
  interrupt-time allocations share. *To measure at bring-up,* with the reserve's sizes
  (§3.13).
- How many handles a program can make is Linux's matter (memory only), unchanged.
- Preloads are per CPU, at most 21 nodes each, and freed at exit.

**Tests (host):** the per-CPU copies (each CPU's distinct, the template untouched, the
alignment kept); `local_lock` pinning the thread; a constructor cache; the hotplug
teardown at exit; then xarray (store, load, erase, `xa_alloc` with limits and wrap,
marks, iteration, `xa_destroy`), idr (alloc in a range, find, replace, remove, for_each,
`idr_preload` with `GFP_NOWAIT` under a spinlock), ida, and the radix tree (insert,
tags, gang lookup by tag, delete); the heap empty at exit, after RCU has freed the nodes.
Planted bugs only for the safety rules: a per-CPU offset not applied (every CPU shares one
copy), a preload not taken under the local lock, a constructor not run, a teardown not
run at exit (a leak), a node freed without RCU.

**As built** (2026-12-07):
- **Linux's, unchanged:** `lib/xarray.c`, `lib/idr.c`, `lib/radix-tree.c` (built-in
  objects); taken: `xarray.h`, `idr.h`, `radix-tree.h`, `lib/radix-tree.h`,
  `percpu-defs.h`, `asm-generic/percpu.h`, `local_lock.h`, `local_lock_internal.h`,
  `cpuhotplug.h`. The layer's own `percpu-defs.h`, which only declared, is gone.
- **The layer's:** `asm/percpu.h`, `linux/percpu.h`, `smp.h`, `cpu.h` and `sched/mm.h`
  (as designed); `layer/src/linux/percpu.c` (the copies, `renku_percpu_init`), `cpu.c`
  (the hotplug states), `radix.c` (`renku_radix_tree_init` and `_exit`); the constructor,
  `SLAB_PANIC` and `kmem_cache_alloc_lru` in `slab.c` and `slab.h`.
- **Found while building:**
  - **Two more lib functions sets.** The xarray and idr call `_find_next_bit` and the
    other searches (`lib/find_bit.c`) and `__bitmap_clear` (`lib/bitmap.c`). Neither file
    builds yet: `find_bit.c` includes `random.h` for `find_random_bit` (`:21`, `:290-310`),
    and `bitmap.c` includes `device.h` (`:10`) for its device-managed bitmaps. Randomness
    is a design of its own, and the device model is group 5. So
    `layer/src/linux/bitsearch.c` holds `find_bit.c:23-288` and `bitmap.c:394-413` as
    marked blocks, unchanged, until the whole files can come in.
  - **`local_irq_disable` and `local_irq_enable`** were missing from the layer's
    `irqflags.h`; `local_lock.h`'s guards use them (`:89-91`). They are RenkuOS's
    `disable_interrupts` and `enable_interrupts` (`interrupts.h:57-61`; a bridge pair),
    each an atomic section, as `local_irq_save` is. With them: Linux's `irq` and
    `irqsave` guards (`irqflags.h:265-269`), its `cleanup.h` include (`:17`), and the raw
    forms, which without `TRACE_IRQFLAGS` are the same (`:237-240`) and which
    `asm-generic/percpu.h`'s `this_cpu` operations use (`:170-172`).
  - **Include order:** Linux's `lockdep.h` includes `smp.h` and `asm/percpu.h` (`:14-15`),
    and `local_lock_internal.h` relies on that. The layer's `lockdep.h` now does too.
  - **A failed start left its hotplug state:** `radix_tree_init` records the state even
    when the cache wasn't made (`radix-tree.c:1605-1607`), so a second start would get
    `-EBUSY` and Linux's warning. `renku_radix_tree_init` forgets the states when it
    fails.
  - **The design's `invoke`** was changed to a refusal (point 4 above): running a
    startup callback from the calling thread would be right only for the PREPARE section,
    and nothing asks for it.
  - **`test_slab`** expected §3.13's refusal of a constructor; it now expects one taken.
  - **`xa_alloc_cyclic`** returns 0 when it wraps; only `__xa_alloc_cyclic` returns 1
    (`xarray.h:968-974`, `:985`). The test had it wrong, not the layer.

**Results** (2026-12-07): the host tests pass (§9, "Per-CPU variables…"), and the five new
planted bugs are caught. On the VM the layer builds, both sides, and links with the
per-CPU section and its bounds; the census rises to 25 files (§7). Nothing of this part
has run on RenkuOS or the card.

### 3.18 The device model

Group 5 (§3.12). After `kgdb.h`, `xarray.h`, `asm/ioctl.h` and `average.h`, it stops the
most files: on the host census (2026-12-07), `i2c.h` 555 (all display files, through
`drm_dp_helper.h`), `firmware.h` 83, `module.h` 29, `pci.h` 28, `dev_printk.h` 21,
`device.h` 13.

**What the ported code uses.** Two sources:
- the symbols P1's build of the modules imports (R3 §8.3,
  `captures/2026-12-04-p1/out-dc/vmlinux-syms-sites.txt`): about 150 in this group, from
  `drivers/base` (devices, managed resources, components, platform devices, firmware), `drivers/pci`,
  `drivers/acpi`, `drivers/i2c`, `drivers/video` (backlight, aperture), `kernel/params.c`,
  `kernel/module`, `kernel/irq` and power management;
- `tools/header-uses.py` (new), which lists each name a Linux header declares and counts
  the ported files using it. In `device.h`: `struct device` 315 files, `dev_get_drvdata` 24,
  `dev_name` 12, `device_create_file` 11, `put_device` 7, `device_add` 2. `dev_printk.h`:
  `dev_err` 170, `dev_info` 110, `dev_warn` 102, `dev_dbg` 72. `devres.h`: `devm_kzalloc` 6,
  `devm_add_action_or_reset` 4, the group calls 2. `module.h`: `MODULE_FIRMWARE` 48,
  `MODULE_LICENSE` 19, `module_init` 5, `module_exit` 7. `moduleparam.h`:
  `module_param_named` 8, `module_param` 4. `firmware.h`: `request_firmware` 4,
  `release_firmware` 6, `firmware_request_nowarn` 2, `request_firmware_direct` 1. `i2c.h`:
  `struct i2c_adapter` 39, `devm_i2c_add_adapter` 11, `i2c_transfer` 8.

  No ported file walks a device, class or bus list: `device_for_each_child`,
  `class_find_device`, `class_for_each_device`, `bus_for_each_dev`, `driver_register` and
  `class_interface_register` are unused, and `bus_find_device` is used only under
  `CONFIG_DRM_AMD_ISP` (`amdgpu_acpi.c:1590-1619`), which is off.

**The parts,** each designed from the sources before it is built, with a VM build after
each:
1. **Devices, kobjects, managed resources, `dev_printk`, modules and parameters, firmware**
   (below). It brings `device.h`, `module.h`, `firmware.h` and `dev_printk.h`.
2. **I2C:** `i2c.h` and the I2C core amdgpu's display buses and DRM's DP AUX adapters
   register with (`devm_i2c_add_adapter`, `i2c_transfer`), and what `i2c.h` includes
   (`acpi.h`, `irqdomain.h`, `of.h`, `regulator/consumer.h`, `rtmutex.h`). The EDID is read
   through it (`drm_edid.c`), so it is on the display path.
3. **PCI:** `pci.h`, config space, BARs and `ioremap`, the interrupt (§4.3), DMA masks and
   mapping (§3.14 waits for `struct device`), the ROM, resizable BAR, and binding amdgpu's
   `pci_driver` to the card (§4.1), with managed resources released at remove and after a
   failed probe. Device links (`smu_v14_0_0_ppt.c:1826`, after `pci_get_class`) come here.
4. **The platform:** ACPI (VFCT, ATIF, ATCS), DMI, backlight, platform devices, components,
   IRQ domains, the VGA arbiter, the aperture handover (§6.3) and the power notifiers.

#### 3.18.1 Part 1: devices, kobjects, managed resources, modules and firmware

**Threats first** (AGENTS.md §9). Part 1 gives programs no new way in: M1 publishes no node
for them (§0, §8).
- **sysfs is off (below), so nothing amdgpu registers there exists.** On Linux that
  includes writable files that set clocks, power limits and fans:
  `power_dpm_force_performance_level`, `pp_dpm_sclk`, `pp_power_profile_mode`,
  `pp_od_clk_voltage` and `pp_features` (`amd/pm/amdgpu_pm.c:2583`, `:2588`, `:2610`,
  `:2611`, `:2617`), and hwmon's `pwm1`, `pwm1_enable` and `power1_cap` (`:3649-3650`,
  `:3668`). No program can reach them. That agrees with §6.2: nothing in M1 changes
  clocks, power or fans. A RenkuOS interface to any of them later gets its own threat note.
- **No module parameter can be changed.** Linux sets them from the module loader's command
  line or sysfs; here neither exists. Each keeps its default, which §6.2 relies on
  (`ppfeaturemask`, `amdgpu_drv.c:202`). The test sets `ip_block_mask` through the control
  node (§4.1).
- **Firmware names come from the card.** amdgpu builds them from IP versions it reads from
  the card's discovery table, and checks the length (`amdgpu_ucode.c:1515-1518`). The
  module refuses an empty name, a leading `/` and any `..` component (M0 §3.2), so a name
  can't leave the firmware folders.
- **No code is unloaded while in use.** A stop is refused while any module holds a
  reference, as Linux refuses `delete_module` (below).
- **Lifetimes are Linux's.** A kobject or device is freed by its release function at the
  last `put`, by Linux's own code (`lib/kobject.c:663-740`); tests check the layer's
  release paths and order (§9).
- **Uevents carry nothing out** of the kernel in M1 (below).

**1. sysfs off: Linux's own stubs.** *This changes the port configuration:* `SYSFS` was on,
as in Linux's build, with the stubs left to this design (§3.16.3).
- With `CONFIG_SYSFS` off, Linux's `sysfs.h` gives stubs: creating a directory, file,
  group or link returns 0 and creates nothing, and removing one does nothing
  (`include/linux/sysfs.h:503-769`). That is Linux's own answer for a kernel without
  sysfs, as `DEBUG_FS` off gives `-ENODEV` (§2). No ported file tests `CONFIG_SYSFS`. In
  the headers it reads, the difference is stubs too: `pci_dev_assign_slot`
  (`pci.h:1260-1264`), `msi_device_populate_sysfs` (`msi.h:394-400`),
  `kernel_param_lock` (`moduleparam.h:319-329`), and `workqueue_sysfs_register`, which
  returns 0 (`workqueue.h:891-896`; no ported queue sets `WQ_SYSFS`). No `Kconfig` of the
  ported directories depends on `SYSFS`.
- **`KERNFS` off too:** sysfs selects it; nothing else in the port does. `kernfs.h` then
  gives its own stubs.
- A departure from §3.2: these stubs don't log once, since they are Linux's own, as
  `DEBUG_FS`'s are.

**2. The headers, taken unchanged** (a change to §3.12, which had the layer write
`device.h`): `device.h`, `dev_printk.h`, `device/bus.h`, `device/class.h`,
`device/driver.h`, `device/devres.h`, `kobject.h`, `kobject_ns.h`, `klist.h`, `sysfs.h`,
`kernfs.h`, `pm.h`, `pm_runtime.h`, `pm_wakeup.h`, `ioport.h`, `uidgid.h`,
`uidgid_types.h`, `highuid.h`, `device-id/acpi.h`, `device-id/of.h`, `notifier.h`,
`firmware.h` and `asm-generic/device.h`.
- With sysfs off, every header `device.h` includes can be taken but one:
  `energy_model.h` (`device.h:16`), which brings the CPU frequency and scheduler topology
  headers (`energy_model.h:4-11`). Its only use in `device.h` is a field under
  `CONFIG_ENERGY_MODEL` (`device.h:731-733`), which is off, and no ported file uses it.
  So the layer's `energy_model.h` is Linux's structures and its stubs for
  `ENERGY_MODEL` off (`energy_model.h:13-103`, `:345-423`) as marked blocks, over
  `types.h` and `cpumask_types.h`.
- Taking Linux's `struct device` whole means every field, inline helper
  (`dev_get_drvdata`, `dev_name`, `kobj_to_dev`, `device_is_registered`) and size is
  Linux's: no field to get wrong. The functions behind the headers are the layer's, as
  `wait.h` is taken over the layer's `wait.c`.
- `asm/device.h`: x86's build generates a one-line wrapper of `asm-generic/device.h`
  (`arch/x86/include/generated/asm/device.h` in Linux's build); the layer's is the same,
  as its `asm/ioctl.h` is.
- With `PM` off (port configuration), `pm_runtime.h` gives Linux's runtime-PM stubs.
- `module.h` and `moduleparam.h` are the layer's (5 and 6).

**3. kobjects: `lib/kobject.c`, as marked blocks.**
- Everything the ported code calls (`kobject_init`, `kobject_init_and_add`,
  `kobject_get`, `kobject_put`, `kobject_del`, `kset_register`, `kobject_set_name`) and
  what they call, unchanged: the reference count, the parent's reference, joining a kset,
  and the cleanup that calls the type's `release` at the last `put` and then drops the
  parent (`kobject.c:663-700`). With sysfs off, `create_dir` (`:67-104`) runs Linux's
  stubs and succeeds, so `state_in_sysfs` is set as on Linux and `kobject_del` runs at
  cleanup as it would there.
- Left out: `CONFIG_DEBUG_KOBJECT_RELEASE` (off; its delay needs `random.h`,
  `kobject.c:20`, `:701-728`) and the namespace type registry (`:1025-1111`), which
  nothing registers.
- **`kobject_uevent_env`: Linux's checks, then no delivery.** Linux marks a "remove" event
  sent, finds the kset, honours `uevent_suppress` and the kset's filter
  (`lib/kobject_uevent.c:476-529`), and then broadcasts over netlink (`CONFIG_NET`) or runs
  the helper program (`:615-616`). With neither, it builds the event and returns 0. The
  layer keeps the checks as a block, then logs the action, the kobject's name and the
  driver's extra variables (rate-limited), and returns 0.
  - **For M2:** DRM's hotplug event is one of these (`drm_sysfs.c:430`, `:451`, `:476`,
    `:510`; `drm_drv.c:609`). On RenkuOS a display hotplug has to reach app_server
    another way; M2 designs it. In M1 the log line shows it.

**4. Devices: `drivers/base/core.c`, the parts the port reaches.**
- **As marked blocks:** `device_initialize` (`core.c:3231-3250`): its lines `:3233-3246` as
  a block; the DMA-coherence line (`:3247`) as `dev_assign_dma_coherent(dev, true)`,
  since `dma_default_coherent` is true on x86 (`dma-map-ops.h:232`); and the swiotlb line
  (`:3248`) left out, as `swiotlb_dev_init` is empty with `SWIOTLB` off
  (`swiotlb.h:200-202`). `device_release` (`:2616-2645`), which frees managed resources, then calls the device's, its type's or
  its class's release, and warns if there is none; `device_ktype`, `dev_uevent_filter`
  and `dev_uevent_name` (`:2665-2696`); `get_device` and `put_device` (`:3870-3885`);
  `dev_set_name` (`:3558-3567`); `dev_driver_string` (`:2468-2478`);
  `device_create_file` and `device_remove_file` (`:3118-3147`); `devm_device_add_group`
  (`:2946`); `dev_err_probe` (`:5149`); `device_register` and `device_unregister`; and
  `devices_init`'s `devices` kset (`:4214`), made at the layer's start.
- **`device_add` and `device_del`: Linux's steps that apply,** in Linux's order
  (`:3643-3834`, `:3919-3989`): take a reference; the name from `init_name`, or the bus's
  name and the id, or `-EINVAL`; take the parent; inherit its NUMA node; `kobject_add`
  under it; the `KOBJ_ADD` uevent; drop the reference. On an error, Linux's unwinding for
  those steps. `device_del` undoes them, with the `KOBJ_REMOVE` uevent.
  Left out, with the reason:
  - sysfs files, class links and attribute groups: sysfs is off (1);
  - `devtmpfs_create_node` for a device with a device number: M1 publishes no node (§0).
    DRM's minors (`drm_drv.c:195`) are where M2 and M3 publish `/dev/gpu` and
    `/dev/graphics` nodes (M0 §4), and they design it;
  - power management: `PM` is off;
  - firmware nodes and device links: `OF` is off, and links come in part 3;
  - `bus_probe_device`: the layer matches no drivers. The one binding, amdgpu's
    `pci_driver` to the card, is part 3's (§4.1);
  - the private part (`dev->p`, `device_private_init`) and its lists of children and class
    devices: no ported code walks them (above). `dev->p` stays NULL, which
    `device_release`'s `kfree(p)` accepts.
- **Classes and buses: a registry, no lists.** `class_create`, `class_destroy`,
  `class_register`'s two namespace checks (`class.c:178-196`) and `class_create_release`
  as blocks. Registering records the class in a list of registered classes, which stands
  for Linux's `class_to_subsys`: `class_create_file` then fails with `-EINVAL` for a class
  not registered, as Linux's does (`class.c:129-142`), and succeeds without a file for one
  that is. `class_unregister` drops it and calls `class_release`. `bus_register` and
  `bus_unregister` the same, for `cec`'s bus (`cec-core.c:471`).

**5. Managed resources: `drivers/base/devres.c`, as marked blocks.** Everything but page
and per-CPU allocations (`devres.c:19-1228`; the page and per-CPU allocations after it are left out): nodes, groups, actions,
`devm_kmalloc`, `devm_kmemdup`, and `devres_release_all`, which releases in reverse order
of adding. Its debug log (`CONFIG_DEBUG_DEVRES`, off) and its tracepoint stub (group 7).
They are released by `device_release` here; at driver unbind and after a failed probe by
part 3, as Linux's driver core does.

**6. `dev_printk`.** `dev_printk.h` unchanged, and `core.c`'s `__dev_printk`,
`_dev_printk` and the `_dev_err` family (`:5019-5069`) as a block: the message is
"driver device: text", with `dev_driver_string` and `dev_name`. Linux then passes the
level and a structure of device details to `vprintk_emit` (`:4993-5002`); those details
are for `/dev/kmsg`'s readers, which RenkuOS hasn't got. So the layer's
`dev_vprintk_emit` gives the level and the text to the layer's `printk` (§3.10), which reads
the level after formatting.

**7. Modules: one `struct module` per Linux module, run in Linux's order.**
- **Linux:** each `.ko` gets a `struct module __this_module`, written by `modpost`, with
  its name, `init_module` and `cleanup_module` (`scripts/mod/modpost.c:1872-1882`), which
  it finds by those symbols (`:666-669`).
  `module_init(fn)` makes `init_module` an alias of `fn` (`module.h:131-136`), and
  `THIS_MODULE` is `&__this_module` (`init.h:172-174`).
- **Here every module is linked into one add-on,** so each name would be defined many
  times. So:
  - **`THIS_MODULE` stays Linux's** (`init.h` is taken), and `__this_module` gets a name
    per module through an assembler label in the header read before any other
    (`renku/renamed.h`, §3.6): `renku_this_module_<module>`, from `__KBUILD_MODNAME`,
    which the build defines per object as Linux's does (`scripts/Makefile.lib:22-23`);
  - **`module_init(fn)`** makes `renku_init_module_<module>` an alias of `fn`, and
    `module_exit` `renku_cleanup_module_<module>`, as Linux's do, with the same type checks
    (`__inittest`, `__exittest`);
  - **a generated file, as `modpost` writes one,** defines each module's `struct module`:
    its name, its init and exit if its objects define them (found with `nm`, as `modpost`
    finds `init_module`), and the reference count. `tools/gen-modules.py` writes it at
    link time. It refuses a module missing from the order list.
- **The order is Linux's dependency order.** Linux loads a module after those it depends
  on. `config/modules.tsv` lists each module with its dependencies, copied from the
  `depends=` field of P1's build (`.modinfo` of each `.ko` in `LINUX_BUILD`, read
  2026-12-07): `drm` on `drm_panel_orientation_quirks`; `drm_kms_helper`, `drm_exec`,
  `drm_buddy`, `drm_suballoc_helper`, `ttm`, `gpu-sched`, `amdxcp` and
  `drm_panel_backlight_quirks` on `drm`; `drm_display_helper` on `drm`, `drm_kms_helper`
  and `cec`; `drm_ttm_helper` on `drm` and `ttm`; `amdgpu` on all of them and
  `i2c-algo-bit`. The generator orders them so that each comes after its dependencies, and
  refuses a cycle. Code Linux builds into the kernel runs first, since Linux runs initcalls
  before any module loads. Of it, only `buddy` is a module built in (P1's
  `modules.builtin:147`), and only it has an init and an exit (`buddy.c:1630-1631`).
  `aperture`, `hdmi` and `dma-resv` are bool options (P1's `.config`: `APERTURE_HELPERS`,
  `HDMI`, `DMA_SHARED_BUFFER`), plain kernel code with no module, like the `lib` files.
- **When:** at the control node's start, after the layer's own start (§3.17), never at
  load (§4.1). If an init fails, the inits already run are undone in reverse and the
  start fails, as `modprobe` stops at a module that fails to load.
- **Stop:** in reverse order. Each module is stopped with Linux's rule: the loader's own
  reference is dropped, and if any other remains, the stop is refused with `-EWOULDBLOCK`
  (`kernel/module/main.c:758-785`). The modules not yet stopped keep running, as after a
  refused `rmmod`, and the stop can be tried again.
- `try_module_get`, `module_put` and `module_refcount` are Linux's (`main.c:935-960`,
  `:795-798`; the base count `:647-657`), as blocks. They are
  reached through `fops_get` and the I2C core.
- **The rest of `module.h`:** `MODULE_LICENSE`, `MODULE_FIRMWARE`, `MODULE_DEVICE_TABLE`
  and the other information macros write to `.modinfo`, which the build refuses
  (`config/refused-sections.tsv`); here they expand to nothing. `MODULE_IMPORT_NS` and
  `module_name` as Linux's. The `*_initcall` macros are `module_init`, as Linux's are for
  a module (`module.h:111-129`).

**8. Parameters: the default values.** The layer's `moduleparam.h` keeps Linux's type
checks (`param_check_*`), so a wrong type still fails the build, and writes no
`__param` entry: no loader reads one. So every parameter keeps its initial value. A
settings file, RenkuOS's way of giving a driver parameters, is a later design with its own
threat note: it would reach `ppfeaturemask` and the parameters Linux marks unsafe.

**9. Firmware: `firmware.h` over M0's loader.**
- `request_firmware`, `firmware_request_nowarn`, `request_firmware_direct` and
  `release_firmware` call the `generic/gpu` module's `request_firmware` and
  `release_firmware` (M0 §3.7). Linux's `nowarn` and `direct` variants differ only in
  warnings and fallbacks (`drivers/base/firmware_loader/main.c:968-980`, `:995-1005`;
  M0 §3.1), so both pass `GPU_FIRMWARE_OPTIONAL`, which only silences a missing file.
- **Linux's checks first:** a NULL `firmware_p` is `-EINVAL`; an empty name is
  `-EINVAL`, with `*firmware_p` NULL (`main.c:835-842`). On any failure `*firmware_p` is
  NULL.
- **`struct firmware`** (`firmware.h:13-19`) is allocated by the layer; `data` and `size`
  point at the module's read-only copy, and `priv` holds the module's handle.
  `release_firmware(NULL)` does nothing, as Linux's.
- **Errors:** RenkuOS's errno values are not Linux's, and the bridge carries shared
  constants, never either side's headers (§3.6). So the RenkuOS side gives the module's
  status as one of the bridge's `RENKU_FIRMWARE_*` codes, and `firmware.c` gives each code
  as Linux's errno. `B_ENTRY_NOT_FOUND` is `-ENOENT`, Linux's for a missing file
  (`main.c:498`); `B_BAD_VALUE` is `-EINVAL`, `B_NAME_TOO_LONG` `-ENAMETOOLONG`
  (`:532-536`), `B_NO_MEMORY` `-ENOMEM`; without the module, `-ENODEV`. The other refusals (not a regular file, empty,
  too large, changed between `stat` and `fstat`, a short read) are `-EIO`. *Not verified:*
  Linux's codes for those come from `fs/kernel_read_file.c`, outside the sparse clone. No
  ported caller tests the code: amdgpu turns every failure into `-ENODEV`
  (`amdgpu_ucode.c:1520-1528`).
- **May block** (the module's note, `gpu_module.h:121`): called with interrupts off or
  preemption disabled, the layer warns and returns `-EINVAL` instead of calling it.
- The module is taken with `get_module` at the layer's start and put at its end.

**10. `lib/kasprintf.c` unchanged** (`kasprintf`, `kvasprintf`, `kvasprintf_const`), as
§2 planned: kobject names are made with it.

**Tests (host, lighter, §9):** a kobject's release runs once, at the last `put`, after its
children's; `device_add` and `device_del` take and drop the parent; managed resources are
released in reverse order, and by group; a module stop is refused while a reference is
held and the order is kept; firmware's checks and error codes against a fake module;
`dev_printk`'s prefix. Planted bugs only for the safety rules: a release run twice or not
at all, a stop that ignores a reference, a failed firmware request leaving `*firmware_p`
set, and firmware requested where blocking is not allowed.

**As built (2026-12-07).** What the build showed, and what it changed:
- **The files.** The layer's `device.c` (`core.c`, `class.c` and `power/power.h` blocks, 22
  in all, with the layer's `device_add`, `device_del` and registry), `kobject.c`
  (`lib/kobject.c:13-19`, `:21-1111`), `uevent.c`, `devres.c` (`devres.c:19-1228`),
  `base.h` (`base.h:219-241`), `module.c` and `firmware.c`, and the RenkuOS side's
  `firmware.cpp`. Headers taken unchanged besides those in item 2: `stat.h` with its uapi
  and x86 uapi parts, and `kdev_t.h` with its uapi part (`device.h` reaches them). The
  layer's own: `numa.h` (Linux's, with `nodemask_types.h` for `nodemask.h`, which brings
  `random.h`, `nodemask.h:94`), `asm/sections.h` (`is_kernel_rodata` false: the add-on
  has no kernel rodata, so `devm_kstrdup_const` always copies, `devres.c:1099-1105`) and
  `asm/device.h` (Linux's generic one).
- **The module table:** `tools/gen-modules.py` reads the link's objects with `nm` and
  writes `renku-modules.c`: a `struct module` for each module whose objects define an init
  or exit or use `THIS_MODULE`, and `renku_modules[]` in the order of
  `config/modules.tsv`. Names are fixed as Linux fixes them (`-` and `,` to `_`,
  `scripts/Makefile.lib:19`), since `depends=` holds file names (`gpu-sched`,
  `modpost.c:2010-2037`). It refuses a module missing from the table, an unknown
  dependency, a cycle, an init or exit defined twice, and a built-in that uses
  `THIS_MODULE`: Linux builds built-in code without `MODULE`, where `THIS_MODULE` is NULL
  (`init.h:172-176`). The objects are passed in a list file, one path a line, as paths
  may hold spaces.
- **Three headers needed what Linux's include chains bring.** Each layer header that
  cuts a chain now includes what the chain brought, as §3.16.3's `irqflags.h` does:
  - `struct device_node`: `bus.h` and `class.h` name it before `device.h` declares it
    (`device.h:29-30`, `:42`). Linux's comes through `energy_model.h`'s
    `sched/topology.h`, `topology.h:30` and `arch_topology.h:14` (`gcc -H` on Linux's
    build), so the layer's `energy_model.h` declares it;
  - `vsnprintf` in `lib/kasprintf.c`: Linux's `gfp.h` brings `kernel.h` through
    `mmzone.h` (`gfp.h:7`) and eight more headers to `random.h:7`. The layer's `gfp.h`
    doesn't include `mmzone.h`, so it includes `kernel.h`.
- **Two functions `kobject.c` calls,** which the layer lacked: `strreplace`
  (`lib/string_helpers.c:985-994`, a block in the layer's `vsprintf.c`, beside that file's
  other blocks), and `dump_stack_lvl` with `dump_stack` (`lib/dump_stack.c:103-131`). The
  layer has no stack walker: RenkuOS's `arch_get_stack_trace`
  (`headers/private/kernel/arch/debug.h:38`) is the kernel's private interface, which only
  its own debug code calls. So the layer's `dump_stack_lvl` names the caller, as its WARN
  does (§3.9).
- **`device_del` drops both of a device's holds on its parent:** `kobject_del`'s
  (`kobject.c:619-629`) and its own (`core.c:3988`). So a parent unregistered while a child
  is still added goes at the child's `device_del`, before the child's last put. The test
  had expected the parent to go last; Linux's order is the one kept.
- **The module start has nothing to run yet:** the test link holds the layer alone, so its
  table is empty (`renku_module_count` 0). It fills as part 2 onward brings modules'
  files in.

#### 3.18.2 Part 2: I2C

`i2c.h` stops 548 files on the VM's census (§7), all through `drm_dp_helper.h`. amdgpu's
display buses, DRM's DP AUX channels and the SMU's I2C controllers register adapters
with the I2C core; DRM reads each monitor's EDID through `i2c_transfer`
(`drm_edid.c`). So this part is on the display path.

**What the ported code uses** (`tools/header-uses.py`; P1's imports, §3.18): 21 of
`i2c.h`'s 165 names, chiefly `struct i2c_adapter` (39 files), `i2c_algorithm` 13,
`devm_i2c_add_adapter` 11, `i2c_adapter_quirks` 11, the adapter-data calls,
`i2c_transfer` 8, `i2c_add_adapter` 3, `i2c_del_adapter` 2, `i2c_lock_operations` 2
(`smu_v11_0_i2c.c:641`, `drm_dp_helper.c:2253`); and `i2c-algo-bit.h`'s bit-banging bus.
The modules import six functions of the core: `i2c_add_adapter`,
`i2c_add_numbered_adapter`, `devm_i2c_add_adapter`, `i2c_del_adapter`,
`i2c_new_client_device` and `i2c_transfer` (`i2c-core-base.c:1693`, `:1725`, `:1884`,
`:1858`, `:1048`, `:2355`).

**Threats first** (AGENTS.md §9).
- **No program reaches a bus.** Linux gives programs three ways in, and none exists here:
  - `i2c-dev`'s `/dev/i2c-N` (`drivers/i2c/i2c-dev.c`, `CONFIG_I2C_CHARDEV`), not
    ported;
  - sysfs's `new_device` and `delete_device` (`i2c-core-base.c:1265-1377`), which create
    and remove devices on a bus; sysfs is off (§3.18.1);
  - RenkuOS's own I2C bus manager would be a third: it publishes `bus/i2c/<n>/bus_raw`
    for every bus it has (`bus_managers/i2c/I2CBus.cpp:227-229`), whose `I2CEXEC` ioctl
    runs any transfer a program gives it (`bus_raw.cpp:67-124`). FreeBSD gives
    LinuxKPI's adapters to its own I2C framework (`linux_i2c.c:315-340`). Here the
    adapters stay inside the layer. One of them reaches the board's EEPROM through the
    SMU (bad-page records and FRU data); a program able to write there could corrupt
    them. A later way in, such as DDC/CI for monitor brightness, gets its own threat
    note.
- **A monitor is untrusted.** Its EDID comes over the cable and is parsed by Linux's
  `drm_edid.c`, unchanged, with its checks. The core adds Linux's own: no messages or
  none at all is refused with a warning, an adapter's quirks refuse transfers its
  hardware can't do, and a retry loop is bounded by the adapter's timeout
  (`i2c-core-base.c:2254-2312`).
- **No priority inheritance.** Linux's bus lock is an `rt_mutex`, which lends a waiting
  thread's priority to the holder. RenkuOS's kernel mutex has none: `locks/lock.cpp`
  has no such code, and the kernel mentions none. So a holder at a lower priority can
  delay a waiter at a higher one, for at most one transfer. The bus users are display
  and SMU work, which run at normal priority.
- **An adapter goes only when unused.** `i2c_del_adapter` waits for the last reference
  to the adapter's device (`:1838-1847`), as in Linux; managed adapters go at the
  parent's `device_del` (§3.18.1).

**1. Taken unchanged:** `i2c.h`, `i2c-algo-bit.h`, `device-id/i2c.h`,
`uapi/linux/i2c.h`; and what `i2c.h` includes that compiles as it is: `irqdomain.h`,
`irqdomain_defs.h`, `irqhandler.h`, `of.h` (with `OF` off, its stubs), `property.h` and
`fwnode.h`. Found by compiling `i2c.h` through the port's include path with
`gcc -M -MG` until nothing was missing (2026-12-07): with the three headers below
written by the layer, these nine are all it needs.

**2. Written by the layer: three headers.** Each of Linux's brings in far more than
`i2c.h` uses. Taking them unchanged would take 201 headers, from `suspend.h` through
`swap.h` and `fs.h` to cgroups and quotas (the same test).
- **`acpi.h`** (`ACPI` is on, for the VBIOS, `port-config.tsv`). Here only
  `acpi_handle` (ACPICA's, `include/acpi/actypes.h:424`) and `struct acpi_device`,
  which `i2c.h`'s declarations name (`i2c.h:1077-1115`). The rest is part 4's: the
  ACPI tables, methods and companions amdgpu uses, over RenkuOS's ACPI module.
- **`regulator/consumer.h`:** `REGULATOR` is off in Linux's build (`.config:3293`), and
  no ported file uses a name of it. So it has Linux's forward declarations only
  (`consumer.h:38-41`, `:124`): `i2c_adapter` holds a `struct regulator *` (`i2c.h:762`),
  which only Linux's client probe uses.
- **`rtmutex.h`:** Linux's interface (`rtmutex.h:69-140`), with `struct rt_mutex`
  holding the layer's `struct mutex` (§3.7), which is RenkuOS's. The only users are the
  I2C core's bus lock and mux lock (`i2c.h:741-742`); no ported file names an
  `rt_mutex`. Linux's own `kernel/locking/rtmutex.c` needs the scheduler's priority
  chain, which RenkuOS hasn't got, and a new lock written over Linux's fields would be
  new code where the layer already has a tested mutex. With lockdep off,
  `rt_mutex_lock_nested` is `rt_mutex_lock` (`rtmutex.h:124-128`).

**3. The core: `drivers/i2c/i2c-core-base.c`, the parts amdgpu reaches,** as marked
blocks in the layer's `i2c.c`, like `core.c` (§3.18.1). Linux's file can't be taken
whole: it defines its tracepoints (`CREATE_TRACE_POINTS`), and it reaches GPIO bus
recovery, ACPI and OF device scanning, runtime PM and debugfs.
- **As blocks:** the core lock and the adapter ids (`:63-64`, an idr); the transfer
  tracing key (`:69`); the bus lock operations (`:840-875`, `:1439-1443`);
  `i2c_adapter_dev_release` and `i2c_adapter_depth` (`:1232-1252`);
  `i2c_allocate_adapter_id` (`:1520-1545`); `i2c_add_adapter` and
  `i2c_add_numbered_adapter` (`:1680-1725`; `of_alias_get_id` is `OF`'s stub);
  `devm_i2c_del_adapter` and `devm_i2c_add_adapter` (`:1860-1884`); the quirk checks,
  `__i2c_transfer` and `i2c_transfer` (`:2177-2355`), with the private header's first
  dynamic bus number, atomic-mode test, lock helper and suspend check (`i2c-core.h:21`,
  `:28-62`). The tracepoints are
  in the empty form Linux's `tracepoint.h` gives without them, with the events'
  prototypes (`include/trace/events/i2c.h`), as for kthreads (§3.16.3).
- **`i2c_register_adapter`: Linux's steps that apply,** in Linux's order (`:1547-1678`):
  - the checks: the core started, a name, an algorithm;
  - the default lock operations, the locks, the default timeout of one second;
  - the id, the name `i2c-N`, the bus and type, `device_initialize`;
  - the idr entry, `device_add`.

  Left out, each with its reason:
  - Host Notify interrupts (`:1473-1488`) are set up only for an adapter that declares
    `I2C_FUNC_SMBUS_HOST_NOTIFY`, which none of the ported ones does. Since they need
    IRQ domains (part 4), such an adapter is refused with `-EOPNOTSUPP` and a warning,
    not registered without them.
  - Bus recovery (`:426-474`) runs only for an adapter with `bus_recovery_info`, which no
    ported adapter has. It is refused the same way, as it needs GPIO.
  - Runtime PM and async suspend (PM is off, their stubs); debugfs (off, as in Linux's
    build).
  - The SMBus alert and the OF and ACPI device scans (`:1622-1624`, `:1628-1631`): the GPU's buses
    have no firmware-described devices in M1. ACPI's scan comes back with part 4 if a
    machine needs it.
  - The static board list (`:1633-1634`): no board info is registered, so every bus
    number is dynamic.
  - Notifying I2C drivers (`:1636-1639`): the port has none.
- **`i2c_del_adapter`: Linux's steps that apply** (`:1804-1858`): find and clear the
  id; deregister clients (none can exist, below); `device_unregister`, then wait for
  the release; free the id; clear the device.
- **`i2c_new_client_device` refuses,** with `ERR_PTR(-EOPNOTSUPP)` and a warning. Its
  one caller is `amdgpu_add_thermal_controller` (`legacy_dpm.c:745`), which only the SI
  and CIK power code calls (`si_dpm.c:7363`, `kv_dpm.c:2715`), neither built here
  (`DRM_AMDGPU_SI`, `_CIK` off in Linux's build). A client would need the adapter's
  children walked at removal (`:1765-1802`), and the layer's devices keep no lists.
- **The bus type and adapter type:** Linux's `i2c_bus_type` (`:700-706`) carries the
  client driver hooks and `i2c_adapter_type` (`:1387-1390`) the sysfs groups; here
  the bus has its name only and the type its release only.
- **`i2c_init` and `i2c_exit`** (`:2118-2164`): `bus_register`, `is_registered`, at the
  layer's start after the devices (§3.18.1), and the reverse at its end. The dummy
  driver, the OF and ACPI reconfiguration notifiers and debugfs are left out, for the
  reasons above.

**4. `system_state`** (`init/main.c:134`), which the core's atomic-mode test reads
(`i2c-core.h:32-36`) and amdgpu too (`amdgpu_device.c:4416`): the add-on runs only on a
running system, so it starts at `SYSTEM_RUNNING`. The reboot hook (§4.2) sets it as
Linux's `kernel_shutdown_prepare` does (`kernel/reboot.c:312-316`).

**5. Configuration rows,** each from Linux's build: `I2C_BOARDINFO` y, `I2C_SLAVE` n,
`I2C_MUX` n, `IRQ_DOMAIN` and `IRQ_DOMAIN_HIERARCHY` y (I2C selects IRQ domains,
`drivers/i2c/Kconfig:10-11`; the layer's are part 4), and the `OF` options n, with
`OF` off.

**6. `i2c-algo-bit`,** Linux's module, unchanged: it joins the module table (§3.18.1,
`i2c_algo_bit`, no init).

**Tests (host, lighter, §9):**
- an adapter registered gets `i2c-N`, the next number free; managed adapters go at the
  parent's `device_del`; the number is reused after removal;
- refused: no name, no algorithm, a numbered bus already taken (`-EBUSY`), before the
  core starts, Host Notify, bus recovery;
- `i2c_del_adapter` waits while a reference to the adapter is held;
- the bus lock is held around each transfer, and an adapter's own lock operations are
  used in its place;
- `-EAGAIN` is retried up to `retries` and stops at the timeout;
- each quirk refuses, without calling the hardware; no messages, and none at all, warn
  and are refused;
- `i2c_new_client_device` refuses.

Planted bugs only for the safety rules: quirks not checked, the bus lock not taken, a
removal that doesn't wait, a retry loop without its timeout.

**As built (2026-12-07).** What the build showed, and what it changed:
- **The files.** The layer's `i2c.c`: 20 marked blocks, of `i2c-core-base.c`
  (`:13`, `:59-64`, `:69-70`, `:841-875`, `:1232-1252`, `:1439-1443`, `:1520-1545`,
  `:1680-1725`, `:1860-1884`, `:2177-2355`, and inside the layer's register and delete
  `:1549-1575`, `:1589-1595`, `:1612-1620`, `:1646-1649`, `:1653-1659`, `:1806-1817`,
  `:1838-1857`), of `i2c-core.h` (`:21`, `:27-62`) and of `i2c-boardinfo.c` (`:25-26`,
  where Linux defines `__i2c_first_dynamic_bus_num`). Some ranges above were off by a
  line or two before the build: the private header's block starts at its comment
  (`:27`), the lock functions run to `:875`, and the core lock's block takes its comment
  (`:59-62`). The layer's `main.c` holds `system_state`. Its headers `rtmutex.h`,
  `acpi.h` and `regulator/consumer.h` are as item 2 says; `struct rt_mutex` holds one
  `struct mutex`.
- **Bus recovery is refused where Linux goes on.** Linux registers an adapter whose
  recovery can't be set up, without recovery (`:466-473`: it clears `bus_recovery_info`
  and only `-EPROBE_DEFER` stops the registration, `:1597-1599`). The layer refuses any
  adapter that asks for recovery, before anything is allocated, at Host Notify's place
  (`:1577`). No ported adapter asks for it; one that does would otherwise run without
  the recovery its driver expects.
- **`PREEMPT_COUNT` is on, as in Linux's build** (`config/port-config.tsv`). The atomic-mode
  test reads it (`i2c-core.h:35`), and the layer's `preempt.h` keeps the count that
  `preemptible()` reads. The reimport's check of options without a row looks at copied
  files only, so this one, in a file taken as blocks, was found by reading.
- **Thirteen option rows,** each from Linux's build: `I2C_BOARDINFO`, `IRQ_DOMAIN` and
  `IRQ_DOMAIN_HIERARCHY` on (`drivers/i2c/Kconfig:11`, `:39-41`); `I2C_MUX`, `I2C_SLAVE`,
  `IRQ_DOMAIN_NOMAP`, `GENERIC_IRQ_DEBUGFS`, `SPARC` and five `OF_` options off.
- **`i2c-algo-bit.c` compiles unchanged** on the host build. It is in the module table's
  rows (`i2c_algo_bit`, no init); the test link holds the layer alone, so it is not
  linked yet.
- **Freeing through RCU and the heap count.** The idr gives its radix-tree nodes back
  through RCU (`lib/radix-tree.c:310`), and the RCU thread's frees go to RenkuOS's
  `deferred_free`. So a heap count taken mid-test waits for `rcu_barrier` and the
  harness's deferred frees; without them it showed a block "leaked" per adapter.

#### 3.18.3 Part 3: PCI

`pci.h` stops 66 files on the VM's census (§7). amdgpu reaches its card through it: config
space, the registers and VRAM behind the BARs, bus mastering, the interrupt, DMA, the ROM,
resizable BAR, power states and reset, and its probe and remove.

**What the ported code uses** (`tools/header-uses.py`): 92 of `pci.h`'s 658 names, chiefly
`struct pci_dev` (21 files), `pcie_link_width` 15, `pci_set_master` 11,
`pci_resource_start` and `_len` 10, `pci_clear_master` 6, `pci_domain_nr` 6. amdgpu's
driver file calls `pci_register_driver`, `pci_enable_device`, `pci_disable_device`,
`pci_set_master`, `pci_set_power_state`, `pci_device_is_present`, `pci_wake_from_d3`,
`pci_wait_for_pending_transaction`, `pci_ignore_hotplug`, `pci_get_domain_bus_and_slot`
and `pci_domain_nr` (`amdgpu_drv.c`). The registers and VRAM: `writel` 46 times, `readl`
43, `memcpy_toio` 31, `memcpy_fromio` 25, `iounmap` 11, `ioremap_wc` 7, `memset_io` 7,
`ioremap` 6, `ioremap_cache` 3, `memremap` 2, and the write-combining helpers
(`arch_phys_wc_add`, `arch_io_reserve_memtype_wc`).

**What taking `pci.h` unchanged costs** (`tools/header-closure.py`, new): 38 more
headers. 25 of them come with `interrupt.h` (`hardirq.h`, `asm/ptrace.h`, x86's vectors);
`io.h` brings none, as the layer's `asm/io.h` is its own, and `dma-mapping.h` one
(`dma-direction.h`). With `interrupt.h` written by the layer, `pci.h` needs 11.

**Part 3 is built in four steps,** each designed here before it is built, with a VM build
after each:
1. the device, config space, capabilities, the BARs and `ioremap`, enabling and bus
   mastering, and binding amdgpu's `pci_driver` (below);
2. the interrupt: `interrupt.h`, `pci_alloc_irq_vectors` over the PCI module's MSI, and
   amdgpu's handler on a RenkuOS interrupt handler (§4.3);
3. DMA mapping (§3.14, which waited for `struct device`);
4. the ROM, resizable BAR, power states and reset, the topology queries
   (`pci_get_class`, the upstream bridge, the root port, link speed and width) and the
   error handlers.

**RenkuOS's side** (`renkuos-source`):
- **The PCI module** (`headers/os/drivers/PCI.h:129-228`): the nth device's `pci_info`,
  config reads and writes by bus, device and function, capability lookups,
  `reserve_device` and `unreserve_device`, power states, MSI and MSI-X. Its bus number is
  a virtual one, which on x86 is the real bus, and the domain is always 0: the bus
  manager panics on any other (`bus_managers/pci/pci.cpp`, `PCI::_CreateVirtualBus`). So
  `pci_domain_nr` is 0, as RenkuOS itself has it.
- **64-bit BARs:** `pci_info` keeps each BAR as 32-bit words; for a 64-bit BAR the bus
  manager stores the high halves of the address and of the size in the next slot
  (`pci.cpp`, `PCI::_GetBarInfo`). A resized 16 GiB BAR is read whole that way.
- **The device-manager interface** (`headers/os/drivers/bus/PCI.h:15-58`) binds a driver
  to one device node and has no `reserve_device`. M1's driver is a legacy one (§4.1), so
  it uses the module and reserves the card.
- **Memory types:** `map_physical_memory` takes `B_UNCACHED_MEMORY`,
  `B_WRITE_COMBINING_MEMORY` or `B_WRITE_BACK_MEMORY` (`headers/os/drivers/KernelExport.h:
  118-122`, `:198-200`), as the graphics drivers do (`drivers/graphics/3dfx/driver.cpp:146`).
  The kernel sets the type for the area itself: through PAT when the CPU has it and safe
  mode doesn't turn it off (`arch/x86/arch_cpu.cpp:1515-1526`), otherwise through MTRR
  ranges kept per area (`arch/x86/arch_vm.cpp:576`, `:838`).

**Threats first** (AGENTS.md §9).
- **No program reaches PCI.** M1 publishes one control node, which starts and stops
  amdgpu (§4.1). The layer makes a `pci_dev` only for the card it binds in this step;
  step 4 decides what amdgpu's topology queries may see of other devices, and whether
  anything of theirs is written.
- **The card is reserved** with `reserve_device` before the layer touches it, and
  unreserved after amdgpu is unbound. If another driver holds it, the probe stops with
  `-EBUSY`.
- **Registers are mapped for the kernel only.** Each `ioremap` is a kernel area that is
  not cloneable, so no program can map it (R9 §5.2 describes the existing drivers'
  register sharing). VRAM mappings for programs are M3's, with their own threat note.
- **`ioremap` maps only a bound device's BARs.** Linux's x86 `ioremap` refuses a zero
  size, a wrap (`arch/x86/mm/ioremap.c:198-201`) and normal RAM (`:211-219`), which it
  tells from its resource tree. The layer has no such tree, and RenkuOS gives no public way
  to ask whether a physical range is RAM. So the layer is stricter: a range must lie inside
  a BAR, or the ROM BAR, of a device the layer has bound; anything else gets a warning and
  NULL, as Linux gives for RAM. Two of amdgpu's mappings are outside BARs: the platform
  ROM's copy (`amdgpu_bios.c:238`) and the IP discovery table in system memory
  (`amdgpu_discovery.c:383`). Whether this card reaches either is step 4's to read; until
  then they are refused.
- **Bus mastering is off once amdgpu is unbound.** Without an IOMMU a card left mastering
  can write anywhere in memory (R9 §4.4). Linux leaves a device as the driver left it at
  unbind, and says why (`drivers/pci/pci-driver.c:545-552`). The layer is stricter: after
  remove, a device still enabled or mastering is disabled, with a warning.
- **Managed resources go after a failed probe and after remove,** as Linux's driver core
  releases them (`drivers/base/dd.c:593-597`).
- **Config space keeps Linux's checks:** an access not aligned to its size is refused
  (`drivers/pci/access.c:23-25`, `:35-72`). The layer also refuses an offset past the
  device's config space size, 4,096 bytes for PCI Express, before the bridge is asked.

**1. Headers.** Taken unchanged: `pci.h` and the 11 it needs (`device-id/pci.h`, `io.h`,
`resource_ext.h`, `msi_api.h`, `uapi/linux/pci.h`, `pci_ids.h`, `dmapool.h`, `asm/pci.h`,
`pci_regs.h`, `asm/memtype.h`), and `dma-mapping.h` with `dma-direction.h`, whose
functions step 3 defines. Written by the layer: `interrupt.h`, with only what `pci.h` and
the ported files' declarations need in this step; step 2 designs the rest. Options the
headers test get rows from Linux's build, each with its reason.

**2. The registers: the layer's `asm/io.h`.** x86's accessors (`readl`, `writel`, `readq`,
`writeq` and the rest, `memcpy_toio`, `memcpy_fromio`, `memset_io`) as marked blocks of
`arch/x86/include/asm/io.h`: plain moves through a volatile pointer, which run unchanged
in a kernel add-on. The mapping calls are the layer's, in `io.c` over the bridge:
- `ioremap` maps with `B_UNCACHED_MEMORY`, as Linux's is uncached (`ioremap.c:343`);
  `ioremap_wc` and `memremap(MEMREMAP_WC)` with `B_WRITE_COMBINING_MEMORY`;
  `ioremap_cache` and `memremap(MEMREMAP_WB)` with `B_WRITE_BACK_MEMORY`;
- each is one kernel area, page-aligned around the range, with the offset added back,
  as Linux does (`ioremap.c:221-226`); `iounmap` finds the area and deletes it;
- `arch_phys_wc_add` and `arch_io_reserve_memtype_wc` do nothing and succeed, as the
  kernel sets the area's type itself (above). *To read at build:* Linux's own
  `arch_phys_wc_add` with PAT on (`arch/x86/kernel/cpu/mtrr`, outside the sparse clone).

**3. The device.** The RenkuOS side reads the card's `pci_info` and gives it to the layer,
which makes a `struct pci_dev` as Linux's `pci_setup_device` and `__pci_read_base` do
(`drivers/pci/probe.c`): vendor and device, subsystem, class and revision, `devfn`, a
`pci_bus` with the bus number, the six BARs as resources (64-bit ones from two slots;
memory, I/O, prefetchable and 64-bit flags), the ROM BAR, the config space size, the
PCI Express capability's offset, and a 32-bit DMA mask until the driver sets its own. Its
`struct device` is named `0000:BB:DD.F`, on a `pci` bus type, and added with
`device_add` (§3.18.1). Config reads and writes go through Linux's `access.c` blocks to
the bridge; capabilities are found by Linux's own walk over config space
(`drivers/pci/pci.c`), with its loop limit, not by the module's lookup, so a malformed
list stops as on Linux.

**4. Enabling and bus mastering:** `pci_enable_device` counts its users and sets the
memory and I/O decode bits for the BARs that have resources
(`drivers/pci/setup-res.c:488`, `pci.c:2100-2164`); `pci_disable_device` clears bus
mastering at the last user (`pci.c:2200-2250`); `pci_set_master` and `pci_clear_master`
are Linux's (`pci.c:4162-4240`). The power state at enable is step 4's: D0 is assumed,
as the firmware leaves the card.

**5. Binding.** `pci_register_driver` records the driver; the layer holds one, amdgpu's.
The RenkuOS side's start (§4.1) reserves the card, makes its `pci_dev`, and asks the
layer to probe it: Linux's `pci_match_id` (`pci-driver.c:163-170`, with the helpers it
calls) picks the table entry,
and the probe runs as `local_pci_probe` does (`:336-368`, without runtime PM). A failed
probe releases the managed resources and removes the device. The stop runs the driver's
`remove` as `pci_device_remove` does (`:521-555`), then releases the managed resources,
applies the bus mastering rule above, removes the device and unreserves the card.

**Not in this step:** interrupts (step 2), DMA mapping (step 3), and the ROM, resizable
BAR, power, reset, topology and error-handler calls (step 4). Their functions stay
undefined until then, and the test link lists them.

**Tests (host, lighter, §9),** with a fake PCI module behind the bridge (a config space and
BARs in memory):
- a `pci_dev` from a `pci_info`: a 64-bit BAR read from two slots, the flags, the ROM,
  class, name and config space size;
- config reads and writes reach the bridge; misaligned ones and ones past the config space
  are refused without asking it;
- the capability walk finds a capability, and stops on a list that loops;
- enabling counts and sets the decode bits; bus mastering on and off; disabling at the
  last user clears it;
- binding: the table entry passed to probe; a failed probe releases the managed resources
  and the device, and unreserves; remove runs the driver's remove, releases them, and
  disables a device left mastering, with a warning; a card reserved elsewhere is not
  probed;
- `ioremap` inside a BAR with each memory type, and an unaligned start; outside every BAR,
  a zero size and a wrap refused with a warning; `iounmap` deletes the area.

Planted bugs only for the safety rules: `ioremap` outside a BAR allowed, managed resources
kept after a failed probe, bus mastering left on after unbind, a misaligned config access
allowed.

**As built, step 1 (2026-12-07).** What the build showed, and what it changed:
- **The files.** The layer's `asm/io.h`: six marked blocks, x86's accessors
  (`arch/x86/include/asm/io.h:47-110`) and the declarations of `ioremap_uc`,
  `ioremap_cache`, `ioremap`, `iounmap`, the copies and `ioremap_wc` (`:169-172`,
  `:195-199`, `:203-209`, `:331-332`), and `asm-generic/io.h`'s `ioremap_np` fallback
  (`:1194-1200`), which `linux/io.h`'s `pci_remap_cfgspace` calls (`:101`). It includes
  `cc_platform.h`, as x86's does (`:40`), and `asm-generic/pci_iomap.h`, which
  `asm-generic/io.h` includes (`:21`): in Linux that header is where `struct pci_dev` is
  first declared, and without it `pci.h:327` declared it inside a parameter list. The
  layer's `io.c`: the mapping calls, and x86's copies as one block
  (`arch/x86/lib/iomem.c:6-126`). The layer's `pci.c`: 39 marked blocks, of
  `drivers/pci/pci.h` (the capability walks, `pcie_downstream_port`, the ID match helpers,
  `pci_iov_remove`'s stub), `access.c` (`:23-79`, `:349-558`, `:560-614`), `pci.c` (the
  capability lookups, enable, disable and bus mastering), `probe.c` (`decode_bar`,
  `set_pcie_port_type` with `pci_enable_rrs_sv`, the config space size, the device name),
  `pci-driver.c` (matching, `local_pci_probe`, `pci_device_remove`, `pci_dev_get` and
  `_put`, the registration's fields) and `irq.c` (the generic, empty `pcibios_free_irq`,
  `:278-280`). RenkuOS's side: `layer/src/renku/pci.cpp` (the module, the reservation) and
  `renku_map_physical` in `memory.cpp`.
- **Headers.** Taken besides item 1's: `asm-generic/pci_iomap.h` (above), `cc_platform.h`
  (iomem.c asks it, `:98`) and `bitfield.h` (the capability walk's `FIELD_GET`,
  `drivers/pci/pci.h:156`), each bringing nothing more. The layer's own headers gained what
  the taken ones name, each as Linux has it: `enum page_cache_mode` in `asm/pgtable_types.h`
  (`arch/x86/include/asm/pgtable_types.h:167-176`, for `asm/memtype.h`);
  `devmem_is_allowed`'s declaration in `asm/page.h` (`asm/page_types.h:53`); and
  `is_vmalloc_addr`'s in `mm.h` (`mm.h:1895`). `mmzone.h` now includes `sizes.h` as Linux's
  does (`mmzone.h:26`); that is how `dma-mapping.h` gets `SZ_64K` (`:671`) on Linux, found by
  preprocessing it against Linux's build. `srcu.h` gained an empty `struct srcu_usage`,
  which `notifier.h:76` names in a structure no ported file uses; with these,
  `dma-mapping.h` and `pm_runtime.h` compile on their own.
- **Option rows:** item 1's 32, and four more from Linux's build: `GENERIC_PCI_IOMAP` on
  (declarations only: no ported file calls `pci_iomap`), `NO_GENERIC_PCI_IOPORT_MAP` and
  `ARCH_HAS_CC_PLATFORM` off (Linux's build has no SEV or TDX guest, so `cc_platform_has`
  is the header's `false`, `cc_platform.h:129`), and `PCI_LOCKLESS_CONFIG` on (below).
  **`STRICT_DEVMEM` stays on, as in Linux's build;** the change to off planned during the
  research was dropped. Its only user is `linux/io.h`'s `range_is_allowed` (`:186-200`),
  which no ported file calls; with the option off it allows everything, so the stricter
  value costs only the declaration, and a caller fails to link.
- **The write-combining helpers (the question left open above):** `linux/io.h` defines
  no-op `arch_phys_wc_add`, `_del`, `_index` and `arch_io_reserve_memtype_wc` and `_free`
  when the architecture's header defines none (`io.h:126-143`, `:170-181`). The layer's
  `asm/io.h` defines none, so those apply. The kernel sets each area's memory type itself.
- **Page alignment is RenkuOS's.** `vm_map_physical_memory` maps whole pages around the
  range and returns the address of the range's start inside them (`vm.cpp:2302-2306`,
  `:2062-2064`), as Linux's `ioremap.c:221-226` does, so `io.c` doesn't.
- **`ioremap` is strong UC, stricter than Linux's UC-** (`ioremap.c:353`). RenkuOS maps
  `B_UNCACHED_MEMORY` with PCD and PWT (`X86PagingMethod64Bit.h:170-171`), PAT entry 3,
  which RenkuOS leaves as the firmware set it (`arch_cpu.cpp:336-338`); an MTRR can't turn
  it into write-combining. A memory type that conflicts with one the range already has
  fails the mapping (`vm.cpp:2326-2340`); `ioremap` then warns and gives NULL.
- **Config space.** RenkuOS's x86 config access locks itself: mechanisms 1 and 2 under a
  spinlock with interrupts off (`busses/pci/x86/X86PCIController.cpp:202`, `:230`), ECAM
  as plain memory accesses whose offset is a 12-bit field (`ECAMPCIController.h:58`). So the
  row `PCI_LOCKLESS_CONFIG` is on, as in Linux's x86 build. The module returns all ones for
  a read it refuses (`pci.cpp:52-91`), as Linux's error response does. Linux refuses a
  misaligned access before the bus is asked and leaves the value untouched
  (`access.c:43-44`); the layer's bus operation refuses a device other than its own and an
  offset outside the config space, and Linux's wrapper then gives all ones (`:48-49`).
- **The reservation** fails only against another legacy driver's reservation of the same
  device (`device_manager.cpp:598-600`, `B_NAME_IN_USE`); no driver under
  `drivers/graphics` reserves. That radeon_hd leaves this card alone is §4.1's.
- **Bus mastering upstream is RenkuOS's.** A two-byte write of the command register with
  the master bit set also turns mastering on in every bridge above the device
  (`pci.cpp:1885-1893`), which Linux's `pci_enable_bridge` does on Linux. The layer's
  device has no upstream bridge, so Linux's code there doesn't run. RenkuOS never clears
  the bridges' bits again; what lets the card write memory is its own bit, which the layer
  clears.
- **Matching** is `pci_match_device`'s, without dynamic IDs or an override
  (`pci-driver.c:190-224`), so entries marked override-only don't match. The design named
  `pci_match_id` (`:163-170`), which counts them; that stays, for drivers that call it.
- **Registration** keeps `driver_register`'s refusals: before the bus exists, and a second
  driver of one name (`base/driver.c:155-172`); unregistering one never registered warns
  (`:197-198`). `struct pci_driver` has no list link, so the layer keeps its own list.
- **A failed probe gets the bus-mastering rule too,** not only remove, and the warning is
  a `dev_WARN`: a driver that leaves a card mastering is a driver bug. Managed resources
  are released while the driver is still set, as Linux orders it (`dd.c:597`, then
  `:601`); the layer's `device_del` would release what is left (`core.c:3980`).
- **Enabling** uses the layer's `pci_enable_resources`: Linux's (`setup-res.c:488-535`)
  without the resource tree. A BAR RenkuOS assigned counts as claimed, an unassigned one
  fails the enable as on Linux (`:509-514`), and the ROM counts only with its decoding on
  (`setup-bus.c:386-387`). The power state is taken to be D0 (`pci_update_current_state`
  is the layer's until step 4). x86's own `pcibios_enable_device` and any
  `pcibios_free_irq` are in `arch/x86/pci`, outside the sparse clone, and not read; the
  generic ones are used (`pci.c:1992-1995`, `irq.c:278-280`). The interrupt is step 2's.
- **Step 3 must fix `is_vmalloc_addr` first.** `dma_map_single_attrs` refuses vmalloc
  memory with it (`dma-mapping.h:531`), and the layer's answers only for the start of a
  vmalloc block (§3.13). Nothing calls it before step 3 defines DMA mapping; until it
  answers for any address inside a block, that imported check would pass where Linux's
  refuses.
- **The host syntax check** (`tools/renkuos-syntax-check.sh`) gained
  `headers/private/graphics`: the gpu module's header includes `gpu/gpu_common.h` since
  2026-12-04, and `firmware.cpp` failed the check without it.
- **A zero size and a wrap are refused without a warning,** as Linux refuses them
  (`arch/x86/mm/ioremap.c:198-201`); the test list above said with one. A range outside
  every BAR warns, as designed.
- **Results:** the host tests (`test_pci`, §9) and the VM build (§7). Nothing of this step
  has run on RenkuOS or the card (§11).

**Step 2 in detail: the interrupt (2026-12-07).** §4.3 left one question to design: how
amdgpu's handler, which Linux runs in a hard interrupt, runs on RenkuOS. Part 1 answered most
of it: the layer's interrupt mark (`renku_irq_enter`, §3.16.1), wake-ups from a handler
(§3.16.2), and timers and work queues that may be armed from one (§3.16.3). This step adds
the vector, the handler's installation, and Linux's promises about both.

**What the ported code uses** (`tools/header-uses.py`, and each call site read):
- `pci_alloc_irq_vectors(pdev, 1, 1, PCI_IRQ_ALL_TYPES)`, or `PCI_IRQ_INTX` when the `msi`
  parameter is 0; `pci_irq_vector(pdev, 0)`; `request_irq(irq, amdgpu_irq_handler,
  IRQF_SHARED, name, drm)`; and, at teardown, `free_irq` then `pci_free_irq_vectors`
  (`amdgpu_irq.c:307-371`). Nothing else in the ported files allocates a vector or requests
  an interrupt.
- `disable_irq` and `enable_irq`, once per ring with a fence interrupt, around a reset
  (`amdgpu_fence.c:562-578`, called at `amdgpu_device.c:5040` and `:5081`): they nest.
- `adev->irq.msi_enabled` sets the IH's `RPTR_REARM` (`ih_v7_0.c:252` for this card): with
  MSI, the IH raises the interrupt again while its write pointer is ahead of what was read.
- `pdev->msix_cap`, read by `amdgpu_restore_msix` (`amdgpu_irq.c:280-293`).
- The IRQ domain calls (`irq_domain_create_linear`, `irq_create_mapping`,
  `generic_handle_domain_irq`, `irq_set_chip_and_handler`) serve parts driven by other
  drivers, ACP and the ISP (`amdgpu_acp.c:299`, `isp_v4_1_0.c:97`), and only older IH
  versions create the domain (`cik_ih.c:299` … `ih_v6_1.c:540`); `ih_v7_0` doesn't. They are
  part 4's, as §3.18.2 set (`IRQ_DOMAIN` row).

**Linux's rules** (`linux-7.3`):
- **The handler is never run on two CPUs at once.** An edge interrupt that arrives while it
  runs is marked pending, and the running CPU calls it again (`kernel/irq/chip.c:827-861`).
  amdgpu relies on this: its ring walk takes no lock (`amdgpu_ih.c:209-250`).
- **`amdgpu_irq_handler` claims every interrupt** while its ring is on:
  `amdgpu_ih_process` returns `IRQ_NONE` only when the ring is off or the device is shutting
  down (`amdgpu_ih.c:214-215`, `:249`; handler `amdgpu_irq.c:200-212`).
- **`request_irq`** is `request_threaded_irq` with no thread and `IRQF_COND_ONESHOT`
  (`include/linux/interrupt.h:172-177`). It refuses: `IRQF_SHARED` without a cookie, an
  unknown interrupt, no handler (`kernel/irq/manage.c:2132-2164`); a second handler unless
  both are shared, with `-EBUSY` (`:1628-1631`, `:1819-1827`). From the call on, the handler
  may run (`:2097-2099`).
- **`free_irq`** must not be called from an interrupt (`:1866`), warns for a handler not
  installed (`:1880-1885`), and returns only when no call of the handler is running
  (`:1997-2001`, `:1936`).
- **`disable_irq`** nests, and returns only when no call of the handler is running
  (`:708-728`); it sleeps, so not from an interrupt. `disable_irq_nosync` doesn't wait
  (`:691-706`). **`enable_irq`** undoes one, warns when unbalanced, and at the last one
  resends an interrupt that came in meanwhile (`:770-822`): an edge interrupt is not lost
  while disabled (`chip.c:831-834`).
- **After each handler,** a handler that enabled interrupts gets a warning and they are
  disabled again; `IRQ_WAKE_THREAD` without a thread gets a warning (`kernel/irq/handle.c:
  214-227`).
- **Vectors.** `pci_alloc_irq_vectors` tries MSI-X, then MSI, then INTx with `dev->irq` and
  `min_vecs` 1 (`drivers/pci/msi/api.c:252-297`). MSI needs the device in D0, not MSI-X
  enabled, and not MSI enabled already (`msi.c:422-451`); once on, INTx is disabled in the
  command register, `msi_enabled` set and `dev->irq` is the MSI's (`:376-382`).
  `pci_irq_vector(dev, 0)` is `dev->irq` without MSI (`api.c:311-320`).
  `pci_free_irq_vectors` turns MSI off, enables INTx again and restores `dev->irq`
  (`api.c:379-383`, `msi.c:539-558`). Linux's IRQ numbers are its own, not the CPU's
  vectors (`msi_get_virq`, `api.c:318`).
- **At probe** Linux finds the MSI and MSI-X capabilities (`pcidev_msi.c:12-45`) and reads
  the INTx line into `dev->irq` (`probe.c:1602-1618`).

**What RenkuOS offers** (`renkuos-source`):
- **MSI through the PCI module** (`headers/os/drivers/PCI.h:188-228`): `configure_msi` for a
  power of two of vectors up to what the device offers (`bus_managers/pci/pci.cpp:2444-2487`),
  `enable_msi`, which also enables mastering on the bridges above and sets the device's
  INTx disable bit (`:2522-2553`), `disable_msi` (`:2557-2583`) and `unconfigure_msi`
  (`:2491-2518`). The bus manager reads each device's MSI control register at boot and
  writes it back from that copy (`:2788-2810`, `:2480-2482`).
- **Each MSI goes to one CPU,** edge-triggered, fixed delivery, physical destination, at
  first the boot CPU (`arch/x86/msi.cpp:47-78`). MSI needs the local APIC; the boot menu's
  safe-mode option to disable it turns MSI off (`boot/platform/efi/arch/x86/
  arch_smp.cpp:237`, `msi.cpp:29-31`).
- **MSI-X** is in the module too, but `configure_msix` maps the table's BAR itself
  (`pci.cpp:2601-2688`).
- **Handlers** (`headers/os/drivers/KernelExport.h:73-81`, `:170-173`;
  `system/kernel/interrupts.cpp`):
  - a vector's handlers run under the vector's spinlock, with interrupts disabled
    (`:283-284`, `:362-363`), so one at a time, as Linux;
  - `remove_io_interrupt_handler` takes that lock, so it returns only when no call is
    running (`:531-600`), as RenkuOS's own driver notes (`radeon_hd/gfx8/IhRing.cpp:309-311`);
  - on a level-triggered line the dispatch stops at the first handler that claims the
    interrupt (`:305-317`). A handler that can't tell whether it was its device asks for
    `B_NO_HANDLED_INFO`, which puts it last (`:483-497`, `headers/private/kernel/
    interrupts.h:19`), as the NVMe driver does (`drivers/disk/nvme/nvme_disk.cpp:344`);
  - an edge interrupt is acknowledged before the handlers run (`arch/x86/arch_int.cpp:
    249-256`), and its return value is reduced to handled or not (`interrupts.cpp:381-389`).
    A thread woken in a handler sets `invoke_scheduler` (`scheduler/scheduler.cpp:134-143`),
    and the CPU reschedules when the interrupt ends (`arch_int.cpp:276-280`), whatever the
    handler returned;
  - **there is no way to mask one MSI vector:** the enable counter acts on the interrupt
    controller's lines (`arch_int.cpp:396-406`).
- RenkuOS's drivers set up MSI as `configure_msi`, `enable_msi`, `install_io_interrupt_handler`,
  and undo it in reverse (`radeon_hd/gfx8/IhRing.cpp:230-250`, `:300-314`;
  `intel_extreme/intel_extreme.cpp:454-476`, `:1012-1031`); they use INTx when the pin is 0
  and the line neither 0 nor 0xff (`IhRing.cpp:258-262`).
- **Vector 0 isn't excluded** by `allocate_io_interrupt_vectors` (`interrupts.cpp:650-668`).

**Threats first** (AGENTS.md §9):
- **No program reaches an interrupt.** Only the ported code calls these functions, from
  amdgpu's probe, reset and remove.
- **A handler only on the bound card's own interrupt.** `request_irq` accepts only an IRQ
  number the layer handed out for a device it has bound; anything else is `-EINVAL`, as
  Linux gives for an unknown one. A driver bug can't put a handler on another device's
  vector.
- **No handler outlives its code or its card.** A handler or vectors left at remove, or
  after a failed probe, are freed with a warning, as bus mastering is (step 1).
  `pci_free_irq_vectors` with a handler still installed frees the handler first, with a
  warning: RenkuOS would otherwise keep calling it on a vector given to another device.
  `renku_pci_core_exit` warns if any is left.
- **No interrupt storm from a disabled level line.** A level-triggered INTx line stays
  asserted until the device is served, so a disable that only skipped the handler would
  storm. The layer masks INTx at the device instead (below).
- **A shared INTx line keeps working for the other devices:** amdgpu's handler claims
  everything (above), so it is installed with `B_NO_HANDLED_INFO`, last on the line.
- **Not prevented:** a card that raises interrupts without pause takes CPU time; RenkuOS
  disables a vector that is mostly unhandled only in a `DEBUG_INTERRUPTS` build
  (`interrupts.cpp:322-360`), and amdgpu's handler handles them all. amdgpu bounds one call
  to `AMDGPU_IH_MAX_NUM_IVS` entries per pass (`amdgpu_ih.c:220`).

**The design:**
1. **Headers.** The layer's `interrupt.h` stays its own (Linux's brings 25 headers) and
   gains, as marked lines of Linux's, the `IRQF_` flags (`interrupt.h:74-88`),
   `request_irq` (`:172-177`) and the declarations of `request_threaded_irq`, `free_irq`,
   `disable_irq_nosync`, `disable_irq`, `enable_irq` and `synchronize_irq`. `irq.h` and
   `irqdomain.h`'s domain calls stay part 4's; until then `amdgpu_irq.c` doesn't compile.
2. **The layer's IRQ numbers.** The layer keeps a small table of interrupts, each with its
   own number from 1, as Linux's are its own: an INTx entry made when a device is bound and
   its pin is set with a line other than 0 and 0xff (RenkuOS's drivers' test), and an MSI
   entry while MSI is on. `dev->irq` is the INTx entry's number, or 0. Each entry holds its
   device, RenkuOS's vector, the kind, the handler and cookie, and the state below. Vector 0
   then needs no special case.
3. **Capabilities at bind:** `msi_cap` and `msix_cap` from Linux's lookups
   (`pcidev_msi.c:16`, `:34`). Linux's writes there, which turn off an MSI enable left by
   firmware, are left out: the bus manager owns those registers and writes them back from
   its copy. For the same reason the layer's config write refuses, with a warning, a write
   inside the MSI or MSI-X capability.
4. **`pci_alloc_irq_vectors`** keeps Linux's order and results: MSI-X is not offered (below),
   so `PCI_IRQ_MSIX` alone gives `-ENOSPC`; MSI with Linux's checks, then
   `configure_msi` for one vector and `enable_msi`, undone if either fails; INTx with
   `min_vecs` 1 and `dev->irq`, clearing the INTx disable bit as Linux's `pci_intx`
   (`drivers/pci/pci.c:4374-4389`). `max_vecs` above 1 gets 1 (RenkuOS's MSI may give more,
   but nothing asks). `PCI_IRQ_AFFINITY` and an affinity are refused with a warning:
   nothing uses them.
   **`pci_free_irq_vectors`** frees a handler left (warning), then `disable_msi`,
   `unconfigure_msi`, clears the INTx disable bit and restores `dev->irq`, as Linux.
   **`pci_irq_vector`** is Linux's: `dev->irq` without MSI, the MSI entry's number for 0.
5. **`request_irq`** keeps Linux's refusals and adds the table check; a thread function is
   refused with a warning (nothing uses one). Then `install_io_interrupt_handler`: flags 0
   for MSI, `B_NO_HANDLED_INFO` for INTx. One handler per entry; a second is `-EBUSY`.
   **`free_irq`** keeps Linux's warnings, removes the RenkuOS handler, which waits for a
   running call, then waits for a replay (below), and returns the name.
6. **The handler path.** RenkuOS calls the layer's RenkuOS-side handler, which calls the
   Linux side with the entry. There, with interrupts disabled:
   - under the entry's lock (a layer spinlock): if it is disabled, an MSI is marked pending,
     an INTx is left to the device's mask; if another CPU is in the handler (a replay), it is
     marked pending and left to that CPU, as `handle_edge_irq`; else marked in progress;
   - `renku_irq_enter`, Linux's handler, `renku_irq_leave`, with Linux's two checks after
     it (`handle.c:214-227`);
   - again under the lock: if pending and not disabled, run it again; else clear in progress;
   - return `B_HANDLED_INTERRUPT` for `IRQ_HANDLED`, else `B_UNHANDLED_INTERRUPT`.
   The entry's lock is held only around its state, never across the handler, as Linux's
   descriptor lock, so the handler may call `disable_irq_nosync` on itself.
7. **`disable_irq` and `enable_irq`.** A count under the entry's lock; Linux's warning for an
   unbalanced enable. `disable_irq` then waits while the entry is in progress (Linux's
   `__synchronize_hardirq` loop, `manage.c:60-61`);
   from an interrupt it warns and doesn't wait. For INTx the first disable also sets the
   device's INTx disable bit, and the last enable clears it: the device then deasserts the
   line, and an interrupt still pending in it asserts it again. For MSI the last enable
   runs a pending interrupt itself, with interrupts disabled and the interrupt mark. Linux
   resends it by asking the interrupt chip to raise it again, or else runs the flow handler
   from a tasklet (`kernel/irq/resend.c:105-108`, `:31-47`); either way the handler runs
   soon, in interrupt context, and sees the ring as a real interrupt would show it.
8. **Unbind.** After the driver's remove and the managed resources (step 1): a handler left
   is freed, then vectors left, each with a `dev_WARN`; then the mastering rule. The INTx
   entry goes with the device.
9. **RenkuOS's side** (`pci.cpp`): `renku_pci_msi_setup` (count check, `configure_msi`,
   `enable_msi`, undo) and `_teardown`, `renku_irq_install` and `_remove` over
   `install_io_interrupt_handler` and `remove_io_interrupt_handler`, and the handler that
   calls `renku_irq_handle`.

**Not in this step:** MSI-X. RenkuOS's `configure_msix` maps the table's BAR with a memory
type of its own, outside the layer's `ioremap` bookkeeping, and how that meets the layer's
mappings of the same BAR is not researched; this card has no MSI-X (R3 §1.1), so it gets
MSI, as Linux would give it. A card with MSI-X and MSI gets MSI; one with MSI-X only gets
INTx, which Linux would not give it: *to revisit with such a card*. Also not here: IRQ
domains (part 4); the interrupt's CPU (RenkuOS balances it); suspend and resume.

**Tests (host, lighter, §9),** with fakes of the module's MSI calls and of
`install_io_interrupt_handler` and `remove_io_interrupt_handler` that keep a vector's
handler and lock:
- vectors: MSI when the device has it, with the INTx disable bit set and `dev->irq` the MSI
  entry's; INTx with `msi` 0 or no MSI; refusals (`min_vecs` 2 with INTx, MSI already on,
  `PCI_IRQ_MSIX` alone); a failing `enable_msi` undone; freeing restores INTx and `dev->irq`;
- `request_irq`: the handler called through the fake vector with the interrupt mark and
  its cookie; refusals (another number, shared without a cookie, no handler, a second
  handler, a thread); INTx installed with `B_NO_HANDLED_INFO`;
- `free_irq` from an interrupt and twice warns; `disable_irq` nests and an unbalanced enable
  warns; an MSI while disabled runs at the last enable, once; an INTx disable sets the
  device's bit and the enable clears it; `disable_irq` waits for a handler running on
  another thread;
- remove or a failed probe that left a handler and vectors: both freed with a warning;
  `pci_free_irq_vectors` with a handler left; a write into the MSI capability refused.

Planted bugs only for the safety rules: `request_irq` accepting another device's number; a
handler left installed after unbind; `disable_irq` not waiting for a running handler; an
INTx disable that doesn't mask the device.

**Step 2, as built (2026-12-07).** In the dev tree, `layer/src/linux/irq.c` (new, MIT),
`pci.c`'s vectors, `layer/include/linux/interrupt.h`, and the RenkuOS side in
`layer/src/renku/pci.cpp`, as designed above, except:
- **`PCI_IRQ_MSIX` alone gives `-EINVAL`, not `-ENOSPC`.** For a device without MSI-X,
  Linux's `__pci_enable_msix_range` returns `pci_msix_vec_count`'s `-EINVAL`
  (`drivers/pci/msi/msi.c:824-826`, `api.c:70-79`); the layer gives what Linux gives such a
  device. The design above said `-ENOSPC`.
- **The handler and its cookie are read under the entry's lock,** for each call, and
  `free_irq` clears them under it before waiting for a running call. Read outside it, a
  replay from `enable_irq` could have called a handler that `free_irq` had just removed.
- **A request starts the interrupt enabled,** as `irq_startup` resets the count
  (`kernel/irq/chip.c:279`): a disable count left from before is dropped, and an INTx
  masked by it is unmasked.
- **At unbind the INTx entry keeps its number,** and only a handler left on it is freed
  (with the warning); the entry goes with the device. The design's step 8 holds otherwise.
- **`IRQ_NOTCONNECTED`** comes with the marked lines (`interrupt.h:144-177`), and
  `request_irq` refuses it with `-ENOTCONN`, as Linux (`manage.c:2132-2133`).
- **Error codes across the bridge** are named, as the firmware bridge's are:
  `RENKU_IRQ_NO_MEMORY` and `RENKU_IRQ_REFUSED`. A failed install is `-ENOMEM` or
  `-EINVAL`; a failed MSI setup is `-ENOSPC` (no vector) or `-EINVAL`, and
  `pci_alloc_irq_vectors` then tries INTx, as Linux goes on after a failed MSI.
- **MSI needs the device in D0,** as Linux (`msi.c:428`). The layer's device is in D0 once
  enabled (step 1), as amdgpu has it before it asks for vectors.
- **The host tests share one fake PCI module** (`tests/host/fake_pci.c`), with the MSI
  calls and the vectors added; `test_pci` uses it too.
- **Tested less than listed above** (lighter testing, §9): `free_irq` from an interrupt,
  MSI already on, and `min_vecs` 2 with INTx are not tested; the planted bugs ran for this
  step's four rows only, and the host suite ran once.
- **Results:** the host tests (`test_irq`, `test_pci`, §9) and the VM build (§7). Nothing
  of this step has run on RenkuOS or the card (§11).

**Step 3 in detail: DMA mapping (designed 2026-12-07).** §3.14 designed DMA without an
IOMMU: Linux's direct mapping, the DMA address the physical one, checked against the
device's mask, no bounce buffers. This step builds it on step 1's `struct pci_dev`, and
first fixes `is_vmalloc_addr`. Sources: `linux-7.3` `kernel/dma/mapping.c`, `direct.c`,
`direct.h`, `include/linux/dma-direct.h`, `dma-mapping.h`, `mm/vmalloc.c`,
`drivers/pci/probe.c`.

*What the ported code uses* (`tools/header-uses.py`, 22 of `dma-mapping.h`'s 117 names;
`dma-direct.h` none). Out of line, for the layer to give: `dma_map_page_attrs` and
`dma_unmap_page_attrs` (TTM's pool, `ttm_pool.c:303`, `:321`; the GART table,
`amdgpu_gart.c:81`, `:145`), `dma_map_sgtable` and `dma_unmap_sg_attrs` (`amdgpu_ttm.c:838`;
`drm_prime.c:683` and `amdgpu_dma_buf.c:252`, M3's), `dma_map_resource` and its unmap
(`amdgpu_ttm.c:1162`, `amdgpu_vram_mgr.c:721`, both for another device's import, M3's),
`dma_alloc_attrs` and `dma_free_attrs` (TTM's coherent path, `ttm_pool.c:207`, `:263`; the
interrupt ring through `dma_alloc_coherent`, `amdgpu_ih.c:65`, `:128`), `dma_set_mask` and
`dma_set_coherent_mask` (through `dma_set_mask_and_coherent`, `gmc_v12_0.c:918`),
`dma_addressing_limited` (`amdgpu_ttm.c:2127`) and `dma_max_mapping_size`
(`drm_prime.c:862`). The rest are the header's inlines. Every page mapping of the ported
code lies inside one of the layer's blocks: TTM maps a whole block of its order, and the
GART table maps `table_size` of a block of the order that holds it (`amdgpu_gart.c:133`,
`:145`).

*Linux's rules, kept:*
- **Every map goes through `dma_map_phys`** (`mapping.c:153-187`): no `dma_mask` warns once
  and fails (`:163-164`); an invalid direction is a `BUG_ON` (`:161`). `dma_map_page_attrs`
  refuses `DMA_ATTR_MMIO` (`:195-196`); `dma_map_resource` is `dma_map_phys` with it
  (`:363-368`), and its unmap does nothing (`direct.h:94-96`).
- **The direct map** (`direct.c:668-723`): the DMA address is the physical one, and
  `dma_capable` (`dma-direct.h:137-157`) accepts it only if its last byte is within
  `min_not_zero(*dma_mask, bus_dma_limit)`. If not, `dev_WARN_ONCE` and
  `DMA_MAPPING_ERROR`, where Linux would bounce (no `SWIOTLB`, §3.14).
- **Scatter tables** (`direct.c:575-620`, `mapping.c:240-342`): each entry mapped in turn;
  on a failure the entries before it are unmapped and `-EIO` returned; `dma_map_sgtable`
  sets `nents`, `dma_map_sg_attrs` gives 0 for an error.
- **Coherent memory** (`mapping.c:633-715`, `direct.c:117-155`, `:202-290`): no
  `coherent_dma_mask` warns once; `__GFP_COMP` warns and fails; the zone flags are
  cleared; the size is rounded up to pages; the zone is the one the mask falls in
  (`GFP_DMA32` at or below 32 bits), and a block above the mask is freed and the
  allocation retried with `GFP_DMA32`, then failed (`direct.c:136-151`). The memory is
  zeroed; the handle is the physical address. A free with interrupts disabled warns
  (`mapping.c:700`).
- **Masks** (`mapping.c:930-963`, `direct.c:725-746`): `dma_set_mask` needs `dma_mask`,
  and both accept 32 bits or more. Linux also accepts a smaller mask that covers all
  RAM; the layer refuses it (`-EIO`), as §3.14 designed: stricter, and nothing ported asks
  for one. The required mask is `max_pfn`'s, rounded up to a power of two less one
  (`direct.c:42-49`); `dma_addressing_limited` compares it with the mask
  (`mapping.c:965-994`; no `dma_range_map`, so all RAM is mapped, `direct.c:788-794`);
  `dma_max_mapping_size` is 0 without a `dma_mask` and `SIZE_MAX` otherwise
  (`mapping.c:996-1013`, `direct.c:796-804`).
- **PCI's defaults** (`drivers/pci/probe.c:2736-2741`): with step 1's masks, `dma_parms`
  points at the `pci_dev`'s, the largest segment is 64 KiB and the segment boundary
  4 GiB. Step 1 set only the masks, so `dma_set_max_seg_size` (`amdgpu_ttm.c:2120`) would
  warn and do nothing (`dma-mapping.h:674-679`). Step 3 adds the other three.

*`DMA_NEED_SYNC` turns off.* Linux derives it (`kernel/dma/Kconfig:128-131`) from the arch
sync options, `DMA_API_DEBUG`, `ARCH_HAS_DMA_OPS` and `SWIOTLB`. x86 selects no sync
option, and Linux's build has it from `SWIOTLB` alone. The port has all of them off
(`config/port-config.tsv`), so Linux's own rule makes it `n`; the `y` copied the build
without its reason. Off, the sync calls are the header's empty inlines and
`dma_need_unmap` is false (`dma-mapping.h:476-505`), which is what Linux's direct map
does for a coherent device without bounce buffers (`direct.h:59-86`, `mapping.c:479-499`).
Nothing ported calls the sync functions out of line.

*The layer's own, beyond Linux* (each a check Linux leaves to its debug build or to the
caller; none changes a correct call):
1. **`is_vmalloc_addr` answers for the whole range.** Linux's is a range check:
   `VMALLOC_START` to `VMALLOC_END` (`mm/vmalloc.c:81-86`), the space of vmalloc, `vmap`
   and, on x86_64, `ioremap`. The layer keeps a table of its own: every vmalloc block,
   `vmap` mapping and `ioremap` mapping, each a RenkuOS area, as a range in a red-black
   tree (Linux's `lib/rbtree.c`, already linked) under a spinlock, so the answer works
   with interrupts disabled, as Linux's does. A record is added when the area is made and
   removed when it is freed; `vfree` with interrupts disabled removes it at once and leaves
   the area to the slab daemon (§3.13). Page blocks and `kmalloc` memory are not in it:
   Linux has those in its direct map, and TTM tells them apart with this
   (`ttm_pool.c:215-218`). Overlapping records can't come from RenkuOS's areas; one
   warns and isn't added.
2. **A DMA mapping of memory stays inside one block.** A page or physical address is
   accepted only in one of the layer's live blocks (`page.c`), with the whole range in
   that block. Otherwise it warns and fails. In Linux the range may run into the next
   page of RAM, which the caller owns by contract; here the next block can belong to
   anyone. A zero size, or a range that wraps, is refused the same way, where Linux's
   `dma_capable` would compute an end before the start (`dma-direct.h:140`).
3. **A block isn't freed under a DMA mapping.** Each block counts the mappings of its
   pages, as it counts `vmap`s (§3.14). An unmap finds the block by physical address
   (blocks are physically aligned to their size, as by kernel address), and an unmap that
   matches no mapped block warns (Linux's debug build checks the same,
   `kernel/dma/debug.c`). `__free_pages` of a block still mapped warns and leaves it
   allocated: a leak, never the device writing into freed memory.
4. **Coherent blocks are marked.** `dma_free_attrs` checks the address, handle and size
   against a marked block (§3.14), and `__free_pages` refuses a marked one: freeing it
   twice, or by the wrong call, can't free memory the device still writes.
5. **What isn't given:** `DMA_ATTR_NO_KERNEL_MAPPING` warns and fails (Linux then returns
   a page pointer as the address, `direct.c:182-200`; nothing ported asks). The managed,
   mmap, noncontiguous and `dma_alloc_pages` calls are not defined: a call fails at link
   (`--no-undefined`, §7). `dma_map_single` of `kmalloc` memory fails with a warning:
   heap memory has no page descriptors here (§3.14); nothing ported calls it.

*Threats* (AGENTS.md §9, R9). None of this is reachable by a program in M1; every caller
is amdgpu or TTM. What it guards against is a driver bug made into a device writing the
wrong memory: an address beyond the mask (item 2's checks and `dma_capable`), memory
freed under a mapping (items 3 and 4), a range running into another owner's block
(item 2), and a coherent block freed twice (item 4). `dma_map_resource` maps a physical
range that isn't RAM; as Linux 7.3, the layer checks only the mask. Its callers map
amdgpu's own VRAM aperture for another device's import, which is M3's (§11).

*Where:* `layer/src/linux/vmrange.c` (new, MIT): the range table and `is_vmalloc_addr`;
`slab.c`, `page.c` and `io.c` record their areas in it. `layer/src/linux/dma.c` (new,
MIT): the mapping functions, written from Linux's rules above and citing them, not copied.
`page.c`: the counts, the coherent mark and the lookup by physical address. `pci.c`:
PCI's three defaults.

*Tests (host, kept short):* `test_dma` (new), with the fake RAM above and below 4 GiB:
the masks (31 bits refused, 32 and 44 accepted, no `dma_mask`), the required mask and
`dma_addressing_limited`; a page mapped, inside its block, at the end, past it, of a page
not the layer's, of size 0, above a 32-bit mask (with the warning); a table mapped, and
one with a bad second entry unmapped back with `-EIO`; unmapping, and an unmap of an
address never mapped; `__free_pages` of a mapped block refused, and allowed after the
unmap; coherent memory zeroed, of its order, below 4 GiB for a 32-bit mask, freed with a
wrong size, handle or address refused, and by `__free_pages` refused; `dma_map_single` of
vmalloc memory refused by the header's check. `test_slab`, `test_page` and `test_io`
gain `is_vmalloc_addr` inside, at the end and past each kind of area, and false for page
blocks and the heap. `test_pci` gains the three defaults. Planted bugs, for the safety
rules only: the range table answering only for a start, the in-block check removed, the
free ignoring the count, and the mask check removed.

**Step 3, as built (2026-12-07).** In the dev tree (`d301ee1`): `layer/src/linux/vmrange.c`
and `dma.c` (new, MIT); `page.c`, `slab.c`, `io.c` and `pci.c` changed;
`config/port-config.tsv`. As designed, with these points found while building:
- **The vmalloc block's range record comes from RenkuOS's heap** through the bridge, not
  from `kmalloc`, so the slab's count stays the ported code's blocks. A `vfree` with
  interrupts disabled hands it to `renku_heap_free_deferred`: the bridge's heap free
  needs interrupts on (`bridge.h:176-188`). The first version called the plain free there,
  which the layer's RenkuOS side happens to defer
  (`layer/src/renku/memory.cpp:50-57`); the host harness, which holds the layer to the
  bridge's contract, caught it.
- **`ioremap`'s record is its whole pages.** RenkuOS returns the area's start plus the
  physical address's offset in its page (`src/system/kernel/vm/vm.cpp:2300-2302`,
  `:2380`), as Linux's vmalloc area covers whole pages.
- **Two checks on a page mapping:** the range is held to the page's own block first
  (`renku_page_dma_range`), then counted in the block found by physical address. Without
  the first, an offset past the page's block could land in another block that the lookup
  by physical address alone would accept. The planted bug removes the first; the second
  still refuses, with another warning, and the test sees the difference.
- **Each block's physical alignment is checked** when it is made, which the lookup by
  physical address relies on; `memory.cpp` asks RenkuOS for it (`:130-139`).
- **Coherent memory with a mask below 32 bits fails:** Linux would use `GFP_DMA`
  (`direct.c:51-71`), which the layer refuses (§3.14). Only a zero mask can get there, as
  `dma_set_coherent_mask` refuses the rest; it warns first, as Linux does
  (`mapping.c:639`).
- **`autoconf.h` was stale.** It is generated from `port-config.tsv`
  (`tools/gen-autoconf.py`) and tracked, and nothing rebuilt it, so the first host runs of
  this step still had `DMA_NEED_SYNC` on. It was regenerated (only that line changed) and
  every host test rerun. The host Makefile now regenerates it before any rule when the
  table is newer, and stops if the generator refuses. The RenkuOS build uses the tracked
  file.
- **Warnings are once per site,** as Linux's `_ONCE`: `test_dma` checks each the first
  time and only the result after. `__free_pages` has one site for all its refusals.
- **Results:** `test_dma` 98 checks and `test_pci` 156 (with the DMA defaults and
  `ioremap`'s ranges), 0 failures; the whole suite once after the regeneration, 26 host
  tests and the generator script, 0 failures. The four planted bugs were caught; the
  in-block one first broke the build (an unused variable under `-Werror`) and was
  rewritten. The planted bugs ran before the regeneration, which changes nothing they
  test. The VM build (§7). Nothing of this step has run on RenkuOS or the card (§11).

**Step 4 in detail: the ROM, resizable BAR, power, reset, the topology and the error
handlers (designed 2026-12-07).** Steps 1 to 3 gave amdgpu its card. This step gives the
PCI calls that remain: 27 out-of-line functions of `pci.h` that the ported files call and
the layer doesn't define (`header-uses.py`-style scan of the 1,067 objects' sources). Sources:
`linux-7.3` `drivers/pci/pci.c`, `probe.c`, `rom.c`, `rebar.c`, `vc.c`, `search.c`,
`pcie/aspm.c`, `drivers/pci/pci.h`, `include/linux/pci.h`, `arch/x86/pci` (added to the
clone's sparse checkout for this step, §SOURCES), and amdgpu's callers; RenkuOS's
`bus_managers/pci`.

*Three findings put most of this on M1's path,* not only on suspend or reset:
- **Every start saves and restores the card's config space.** `amdgpu_device_init` calls
  `amdgpu_device_cache_pci_state`, then `pci_restore_state` (`amdgpu_device.c:4194-4195`).
  The cache is `pci_save_state` and `pci_store_saved_state` (`:6475-6502`), and it also
  saves the two switch ports above the card when they are AMD's
  (`amdgpu_device_cache_switch_state`, `:6416-6447`): on the RX 9060 XT they are, `1002:1478`
  and `1002:1479` (R3 §1.1).
- **A second start in one boot resets the card.** Once the PSP's firmware has run, soc24
  asks for a reset at init (`soc24.c:242-257`, its sign-of-life register), and
  `amdgpu_device_init` does it before anything else is set up (`amdgpu_device.c:4043-4064`).
  For MP1 14.0.2, this card's (R3 §1.3), the method is mode1 (`soc24.c:174-196`), whose
  PCI half is the same cache, `pci_clear_master`, the SMU's reset, then
  `amdgpu_device_load_pci_state` (`amdgpu_device.c:4937-4972`). §4.4's runs start and stop
  amdgpu more than once per boot.
- **amdgpu picks BACO runtime power management on this card** ("Using BACO for runtime
  pm", R3's Linux log; `amdgpu_device.c:607-688`, which `amdgpu_kms.c:156` calls whatever
  `CONFIG_PM`). Its probe then calls `pci_wake_from_d3` and looks up functions 1 to 3 of
  the card's slot (`amdgpu_drv.c:2496-2537`, `amdgpu_get_secondary_funcs` at `:2223-2242`).
  With `PM` off nothing ever suspends it, but those calls run.

*What the ported code calls, by what reaches it in M1* (this port's options: `PM`,
`PCIEASPM`, `PCIEAER`, `PCI_P2PDMA`, `VGA_SWITCHEROO` off, `ACPI` on):
- *on every start:* `pci_save_state`, `pci_store_saved_state`, `pci_restore_state`
  (above); `pci_wake_from_d3`, `pci_get_domain_bus_and_slot` (above);
  `pci_enable_atomic_ops_to_root` (`amdgpu_device.c:4018-4022`); `pcie_get_speed_cap`,
  `pcie_get_width_cap`, `pcie_bandwidth_available` (`:5860-5900`); `pci_pr3_present`
  (`:2078-2080`); `pci_rebar_bytes_to_size` (`:1093`); and `pci_map_rom`, `pci_unmap_rom`
  when ACPI's VFCT has no image (`amdgpu_bios.c:521-577`, below);
- *on a second start:* `pci_load_saved_state` and the restore again (mode1, above);
- *at every stop:* `pci_wait_for_pending_transaction` (`amdgpu_drv.c:2572-2573`);
- *only if the root bus has a memory window above 4 GiB:* `pci_rebar_get_max_size`,
  `pci_resize_resource` (`amdgpu_device.c:1128-1142`, below);
- *never in M1:* `pci_set_power_state` and `pci_ignore_hotplug` (ATPX runtime suspend,
  `amdgpu_drv.c:2911-2919`, and the switcheroo callback, `amdgpu_device.c:1694`, `:1711`;
  both need `VGA_SWITCHEROO`); `pci_device_is_present` (resume, `amdgpu_drv.c:2695`,
  `:2956`); `pci_reset_function` (`AMD_RESET_METHOD_PCI`, `amdgpu_device.c:1077-1080`,
  never soc24's default); `pci_get_class` (`smu_v14_0_0_ppt.c:1818`, an APU's);
  `pci_get_base_class` (ATRM and ATIF/ATCS through ACPI handles, part 4:
  `amdgpu_bios.c:325`, `amdgpu_acpi.c:1463`); `pcie_get_mps` (a sysfs file,
  `amd/pm/amdgpu_pm.c:1574`); `pci_restore_msi_state` (`smu_v13_0_6_ppt.c`, an MI300's).
  The error handlers (`amdgpu_drv.c:3169-3190`) are called only by Linux's AER and DPC.
  Each still needs a definition to link.

*RenkuOS's side:*
- **Bridges are in `pci_info`:** for a header of type 1 the bus manager reads the primary,
  secondary and subordinate bus numbers (`pci.cpp:1683-1688`), and `get_nth_pci_info` lists
  bridges with the rest. The bus numbers are the real ones on x86 (step 1); the card is on
  bus 45 there, Linux's `2d` (P2's syslog and R3's log).
- **No resizable BAR, AER or DPC:** the bus manager only names those capabilities
  (`pci_info.cpp:359`, `:396-397`, `:413`). A BAR keeps the firmware's size; nothing calls a
  driver's error handlers.
- **Power states:** `set_powerstate` writes the PM control register and waits 10 µs after
  leaving D3 (`pci.cpp:2148-2160`); Linux waits `d3hot_delay`, 10 ms
  (`drivers/pci/pci.h:262`, set by `pci_pm_init`, `pci.c:3201-3275`).
- **MSI** is the bus manager's (step 2): `configure_msi` allocates vectors and writes the
  address and data (`pci.cpp:2207-2250`), `enable_msi` sets the enable bit
  (`:2286-2316`). Nothing rewrites a configured MSI without allocating again.

*Threats first* (AGENTS.md §9). Nothing here is reached by a program: M1 publishes only
the control node (§4.1). The threats are the ported code, or a malformed card or firmware,
reaching beyond the card.
- **Only the bound card is written.** The layer now makes `pci_dev`s for the bridges
  above the card, for amdgpu's link and topology reads. Their config space is read-only:
  a write warns once and fails (`PCIBIOS_SET_FAILED`, which `pci_write_config_*` turn into
  `-EIO`), before the bridge is asked. Linux's own reachable paths never write them (above:
  the switch state is written back only by the AER slot reset,
  `amdgpu_device.c:6274-6370`, `:6318`); the layer makes sure of it. Where a Linux path
  would write a parent as a side effect, the layer leaves out what triggers it (L1
  substates, below; the root port's RRS visibility, below).
- **No other device is made.** The card's other functions (its audio, `1002:ab40`) and
  the rest of the bus get no `pci_dev`, so `pci_get_*` find only the card and its
  bridges, as on a system where those functions aren't there. amdgpu's lookups for them
  then take their "absent" branches (`amdgpu_drv.c:2235-2240`; `smu_cmn.c:1275-1277`
  answers "enabled").
- **Bridges map nothing.** Their BARs get no resources, so `ioremap` keeps refusing all but
  the bound card's (step 1's rule), and they aren't reserved: the layer never drives them.
- **The topology is checked, not trusted.** The chain is built from RenkuOS's bus numbers:
  each step must find exactly one bridge whose secondary bus is the current bus, whose
  primary bus is lower, with at most 32 steps (the bus number only goes down, so it can't
  loop; 32 is far above any real depth). Anything else stops the chain there with a
  warning, and the card is bound with what was found, as in steps 1 to 3.
- **The ROM is read inside its BAR.** `pci_map_rom` maps the ROM BAR through `ioremap`
  (step 1's rule) and Linux's image walk stays whole: each header and data structure
  bounds-checked against the mapping, sizes clamped to the BAR (`rom.c:99-235`). The layer
  never sets `IORESOURCE_ROM_SHADOW` or `pdev->rom`: on x86 Linux those point at the
  `0xC0000` copy and a boot-loader copy (`arch/x86/pci/fixup.c:354-397`,
  `common.c:648-668`), system memory outside any BAR, which `ioremap` refuses anyway.
- **The firmware's assignment stays.** `pci_resize_resource` fails as Linux does for a host
  bridge whose configuration must be kept (`rebar.c:298-306`, `preserve_config` at `:305`): RenkuOS's
  bus manager owns the address space.
- **MSI stays the bus manager's.** The layer's `pci_restore_msi_state` checks, and doesn't
  write (below).
- **No reset methods, no power changes** in M1 (below): the code that would put the card
  through them is out of M1 (§1), and each would write more than the card's own
  registers or need ACPI.

*The design:*
1. **The topology.** At bind, after reserving the card and before making its `pci_dev`,
   the layer walks the bus manager's list (`renku_pci_get_nth`) up from the card's bus, as
   above. Each bridge becomes a `pci_dev` as `pci_setup_device` makes one
   (`probe.c:2016-2110`), header type 1, with no BARs, its class, its PCI Express type
   (`set_pcie_port_type`, without the root port's `pci_enable_rrs_sv` write,
   `probe.c:1620-1686`), and a `pci_bus` for its secondary side: `self` the bridge, `parent`
   the bus it sits on. The top bus has no parent and no `self`, as Linux's root bus
   (`pci_is_root_bus`, `include/linux/pci.h:760-763`), and no resources. The card's bus is
   the last bridge's secondary bus, so `pci_upstream_bridge` (`:827-834`) walks the chain,
   and set_pcie_port_type's correction of a wrongly typed port runs as on Linux. Bridges are
   added to the device model, root first, each the parent of the next and of the card
   (`dev.parent`, as `pci_setup_device` sets it from `bus->bridge`), and removed in the
   reverse order after the card at unbind. `struct renku_pci_info` gains the three bus
   numbers for a header of type 1.
   *Enabling behind bridges.* Linux's `pci_enable_device` first enables every bridge above
   and sets its bus mastering (`pci_enable_bridge`, `pci.c:2078-2098`, from `:2117-2119`).
   RenkuOS's bus manager does the bus-mastering half itself: when a driver sets bus
   mastering on a type 0 device with a word write to its command register, it sets it on
   every bridge above (`pci.cpp:1878-1893`, `_EnableBusMasterOnBridges` at `:2490-2524`,
   whose comment names Linux's `pci_enable_bridge`), and Linux's `pci_set_master` writes
   that word. The bridges' decoding is the firmware's and the bus manager's, as their
   windows are. So the layer's `pci_enable_bridge` doesn't write a bridge it only reads; it
   leaves the bridge to RenkuOS.
2. **Config access by bus and slot.** A bus's operations find the device by its `devfn`
   among the layer's devices on that bus (Linux's `bus->devices` list): none gives
   `PCIBIOS_DEVICE_NOT_FOUND`, so `pci_bus_read_dev_vendor_id` and so
   `pci_device_is_present` answer as on Linux; a bridge's write warns and fails (above);
   the card keeps step 1's and step 2's checks.
3. **What `pci_init_capabilities` sets up** (`probe.c:2650-2681`), for the card: the save
   buffers (`pci_allocate_cap_save_buffers`, `pci.c:3524-3543`, with VC's,
   `vc.c:414-429`); power management (`pci_pm_init`, `pci.c:3201-3275`: the PM capability,
   D1 and D2, PME, the delays; PME off and the card brought to D0 if it isn't, as Linux does
   at every boot, through Linux's `pci_power_up`, `:1329-1406`, which waits the 10 ms
   RenkuOS's doesn't); the resizable BAR's capability (`pci_rebar_init`,
   `rebar.c:52-55`). Also, from `pci_setup_device`: `supported_speeds`
   (`probe.c:2077-2078`, `pci.c:6094-6121`) and `is_thunderbolt` (`probe.c:2071`, `:1697-1705`,
   `pci_find_vsec_capability`, `pci.c:662-682`). For a bridge: the save buffers,
   `supported_speeds`, `is_thunderbolt` and the PM capability's offset, read only.
   Left out, each with its reason: `pci_configure_device` (MPS, tags, LTR, L1 substates,
   `probe.c:2453-2462`), the PCI core's choices at enumeration, which on RenkuOS are the bus
   manager's; `pci_init_reset_methods` (below); ATS, PRI, PASID, PTM, AER, DPC, TPH, DOE and
   IOV, off in the port. `pci_set_removable` (`probe.c:2086`, `:1757-1783`) leaves the card
   fixed, as x86 does without ACPI's external-facing mark (`arch/x86/pci/acpi.c:340-352`);
   that mark is part 4's.
4. **Save and restore:** Linux's `pci_save_state`, `pci_restore_state`,
   `pci_store_saved_state`, `pci_load_saved_state` and `pci_load_and_free_saved_state`
   (`pci.c:1658-1990`), `vc.c`'s save and restore (`:353-405`), LTR's
   (`pcie/aspm.c:30-68`) and the resizable BAR's restore (`rebar.c:223-252`), as marked
   blocks. Options off give `drivers/pci/pci.h`'s stubs (DPC `:930-941`, ATS, PRI, PASID
   `:964-983`, IOV `:1031`, TPH `:1062-1069`, PTM `:1074-1083`, AER `:1332-1349`); ACS's
   enable is Linux's (`pci.c`, `pci_enable_acs`), which writes the card's own ACS control
   only. **L1 substates are left out:** `pci_restore_aspm_l1ss_state` writes the parent's
   registers as well as the card's (`pcie/aspm.c:125-206`). The layer doesn't record
   `l1ss` (`pci_configure_aspm_l1ss`, `:69-81`, is never called), so Linux's own
   `!pdev->l1ss` check skips both save and restore. The card's L1 substate registers then
   aren't restored after a reset; at a start, restore follows save with nothing between.
   On a bridge, save is reads only; a restore of a bridge would be refused by item 2, and
   nothing in M1 asks for one.
5. **MSI after a restore.** Linux's `pci_restore_msi_state` rewrites address, data and
   enable from its descriptor (`msi/msi.c`, `__pci_restore_msi_state`). Here the bus
   manager wrote them, and has no call to write them again (above). So the layer records
   the MSI capability's control, address and data right after the bus manager's setup
   (step 2), and its `pci_restore_msi_state` reads them back: equal, nothing to do; not
   equal, a warning, and nothing is written. At a start the restore follows the save
   directly, and the init reset comes before amdgpu asks for its interrupt; so on M1's
   paths they are equal. After a reset with MSI on (recovery, not in M1) they may not be:
   that is §11's.
6. **The ROM:** `rom.c`'s `pci_enable_rom`, `pci_disable_rom`, the image walk,
   `pci_map_rom` and `pci_unmap_rom` (`rom.c:51-300`), as marked blocks. The ROM BAR is
   step 1's resource: RenkuOS's address and size, its enable bit from config space. Linux's
   `pci_assign_resource` for an unassigned ROM (`:246`) becomes a refusal, `NULL`: the
   layer assigns no addresses. amdgpu's order on this card (`amdgpu_bios.c:521-577`): ATRM
   and VFCT need ACPI (part 4) and return false until then; the VRAM BAR copy only if the
   card needs no posting; `amdgpu_prefer_rom_resource` is false (no shadow, and no
   `vga_default_device` until part 4's arbiter, `:513-519`), so the platform copy, absent,
   then the ROM BAR. On Linux this card's image came from VFCT (R3 §1.4); whether its ROM
   BAR holds the same image is read at stage A.
7. **Resizable BAR:** `rebar.c`'s size helpers and lookups (`:30-168`) as marked blocks;
   `pci_resize_resource` is Linux's first check with `preserve_config` set: `-ENOTSUPP`,
   which amdgpu takes quietly (`amdgpu_device.c:1163`). amdgpu doesn't get that far here:
   it resizes only when the root bus has a memory window above 4 GiB (`:1128-1142`), and
   the layer's root bus has none. If the firmware gave BAR 0 less than VRAM, amdgpu works
   through the smaller BAR, as Linux does after a refused resize. *Not read:* BAR 0's size
   under RenkuOS on this machine (Linux saw 16,384 MiB, R3 §1.4); the bind's log shows it
   at stage A.
8. **Power:** `pci_wake_from_d3` and `pci_enable_wake` are Linux's (`pci.c:2612-2618`, `:2635-2640`).
   `device_may_wakeup` is false until a program allows wakeup, which nothing here can, so
   they return `-EINVAL` before any write (`:2614-2615`), as on Linux by default.
   `pci_set_power_state` keeps Linux's bounding of the state and its check for the state
   the device is already in (`pci.c:1571-1591`), then refuses every change with a warning and
   `-EIO`, Linux's answer for a state the device can't take (`:1637-1640`). `pci_pr3_present`
   is Linux's with no ACPI companion: false (`:6328-6341`, `if (!adev)`); part 4 gives
   companions. `pci_ignore_hotplug` is Linux's (`:6413-6421`): two flags.
9. **Reset and pending transactions:** no reset methods are recorded
   (`pci_init_reset_methods` isn't called), so `pci_reset_function` returns `-ENOTTY` at its
   first check (`pci.c:5281-5286`, `pci_reset_supported` at `:98-101`), as for a device
   without one. `pci_wait_for_pending_transaction` and `pci_wait_for_pending` are Linux's
   (`:4398-4405`, `:874-890`): reads of the card's status, with sleeps of 100, 200 and 400 ms
   at most.
10. **Link and atomics:** `pcie_get_speed_cap`, `pcie_get_width_cap`,
    `pcie_bandwidth_available`, `pcie_get_mps` and `pci_enable_atomic_ops_to_root`
    (`pci.c:6131-6153`, `:6030-6070`, `:5960-5967`, `:3747-3825`) are Linux's. They read the
    bridges; the only write is the card's own AtomicOp requester bit. With the chain
    built, amdgpu reads the root port's link (`amdgpu_device.c:1957-1968`, `:5860-5878`)
    and passes it to the SMU (`amd/pm/swsmu/amdgpu_smu.c:1814-1843`). Without it, amdgpu
    would take the card for an APU's and use `AMDGPU_DEFAULT_PCIE_GEN_MASK`
    (`amdgpu_device.c:5922-5929`), which allows the chipset Gen 1 and 2 only
    (`amd/include/amd_pcie.h:45-49`): the reason this step builds the chain.
11. **Lookups:** `search.c`'s `pci_get_domain_bus_and_slot`, `pci_get_class` and
    `pci_get_base_class` with `pci_get_dev_by_id` (`search.c:230-242`, `:272-287`,
    `:401-444`), over the layer's pci bus: the card and its bridges.
12. **The error handlers** are kept in amdgpu's `pci_driver` and never called; the card's
    `error_state` stays `pci_channel_io_normal`.
13. **Where it goes:** `layer/src/linux/pci.c` keeps the device, the topology and config
    access; new `pci_state.c` (save and restore, power, reset, link, atomics, from
    `pci.c`, `vc.c`, `aspm.c`) and `pci_rom.c` (`rom.c`, `rebar.c`, `search.c`'s lookups).
    Linux's blocks are GPL-2.0 and keep their headers; the layer's own parts, MIT. The
    RenkuOS side (`layer/src/renku/pci.cpp`) copies the type 1 bus numbers.

*Tests (host, lighter, §9):* the fake PCI module gains bridges (type 1 headers with bus
numbers and PCI Express capabilities) and a ROM image in a BAR.
- the chain: card behind a downstream port, an upstream port and a root port on bus 0;
  `pci_upstream_bridge`, `pcie_find_root_port`, `pci_is_root_bus`; a loop, a bridge twice
  and a missing parent each stop the chain with a warning and the card still binds;
- a bridge's config read works and a write warns and never reaches the fake module;
- lookups: function 0 finds the card and takes a reference, function 1 nothing, the display
  class the card only;
- save, a change in the fake, restore: the card's registers are back, nothing written to
  a bridge, the MSI check quiet; with the MSI registers changed in the fake, a warning and
  no write; store, load, and a load into a device with a different capability size;
- the ROM: a valid image and its true size; a bad signature, a data structure past the
  end, an image length past the BAR, each `NULL` with the enable bit as it was;
- the resizable BAR: sizes, the maximum, a resize refused, the restore writing the size
  the BAR has;
- power: the PM capability read at bind; D0 when in D0, 0; D3hot, a warning and `-EIO`;
  wake, `-EINVAL` and no write; reset, `-ENOTTY`; pending transactions clear, and set
  (one run of the full wait);
- link: speeds and widths, the narrowest link along the chain, atomics allowed and refused
  by the root port and by a switch port.
Planted bugs, the safety rules only: a bridge write allowed through; the ROM header's
bounds check removed; `l1ss` recorded (the restore then writes a bridge).

*Open, for the person:* **`gpu_recovery` in M1's runs.** Its default lets a job timeout
start a soft recovery, a ring reset, then a full GPU reset (`amdgpu_job.c:88-190`,
`amdgpu_device.c:4894-4935`). Reset is outside M1 (§1), and after a reset with MSI on, the
layer can't put MSI back (item 5). With `gpu_recovery=0`, a timeout marks the job failed
and leaves the card (`amdgpu_job.c:186-190`). Setting it would add a second parameter to
§6.2's runs. Not read yet: what amdgpu's stop does with a ring left hung. This doesn't
change step 4's code.

**Step 4, as built (2026-12-07).** In the dev tree (`14b8674`):
`layer/src/linux/pci_internal.h`, `pci_state.c` and `pci_rom.c` (new, MIT AND GPL-2.0,
Linux's lines as marked blocks, 22, 30 and 15 of them, each checked against the clone);
`pci.c`, `renku/bridge.h` and `renku/pci.cpp` changed; the host's fake PCI module, the
harness and `test_pci_state.c`. As designed, with these points found while building:
- **A card not in D0 is refused, not powered up** (a change to item 3). From D3hot
  without No_Soft_Reset, Linux's `pci_power_up` resets the card (`pci.c:1373-1374`,
  `:1386-1394`) and returns 1 so that its caller puts the BARs back (`:1401-1403`,
  `pci_restore_bars` at `:1453`); `pci_pm_init` ignores that answer (`:3191-3195`,
  `:3265`), as nothing is assigned yet at Linux's boot. Here RenkuOS has assigned the
  BARs. So the layer's tail of `pci_pm_init` only reads the state
  (`pci_update_current_state`), and the bind refuses anything but D0 with a log line,
  before the card is in the device model. RenkuOS's 10 µs wait (above) is then never
  relied on.
- **A device joins its bus before its first config read.** Linux's `pci_setup_device`
  reads config space before `pci_device_add` puts the device on `bus->devices`
  (`probe.c:2759`): its bus operations go by number. The layer's go by that list
  (item 2), so `new_device` adds the device first, and takes it off again if it isn't
  kept.
- **Each device holds its parent bridge** until its release, as Linux's `pci_dev` holds
  its bus (`probe.c:2510`) and the bus its bridge (`:1244`, put at `:73-77`). A bridge's
  secondary bus lives inside the bridge, so a card still referenced after unbind keeps it.
- **No host bridge:** the layer's `pcibios_resource_to_bus` is Linux's with no windows,
  offset 0 (`host-bridge.c:52-68`). RenkuOS's host view of a BAR (`PCI.h:50`, `:53`) is its
  PCI address on x86 (`pci_ram_address`, `pci.cpp:129-141`, at `:133`), which is what
  `pci_enable_rom` writes back into the ROM BAR.
- **A bus no bridge leads to is the root bus,** quietly. So a missing parent (a bridge
  whose primary bus no bridge in the list leads to) can't be told from a second root bus,
  and gives no warning; the chain stops there either way. The warnings are for two bridges
  to one bus, a bridge whose primary bus isn't the bus it is on or isn't lower, and more
  than 32. A bridge of the wrong class leaves the card on a root bus of its own, as in
  steps 1 to 3, with a warning; running out of memory fails the bind.
- **The root port's RRS visibility** is left out by splitting `set_pcie_port_type`'s
  block around `probe.c:1637-1638`; `config_rrs_sv` stays 0, and `pci_enable_rrs_sv` is
  gone from the layer.
- **`pci_enable_bridge` does nothing** (*Enabling behind bridges*, item 1).
- **Ranges the compiler and the block checker corrected:** LTR's save and restore end at
  `aspm.c:68` (the design said `:67`; fixed above); the ROM block runs to `rom.c:238`, to
  close `pci_map_rom`'s comment; the resizable BAR's to `rebar.c:169`, its last export;
  the header's stubs for TPH (`pci.h:1068-1069`), PTM (`:1081-1083`), ATS, PRI and PASID
  (`:966-967`, `:974-975`, `:982-983`), AER (`:1347-1351`) and IOV (`:1036-1059`) cover
  the restore calls too. Taken in besides: `pci_power_names` (`pci.c:42-45`),
  `PCI_VSEC_ID_INTEL_TBT` (`pci.h:21`), `PCI_REBAR_MIN_SIZE` (`rebar.c:19`).
- **An image length past the ROM BAR is clamped, not refused:** `pci_get_rom_size` never
  returns more than the BAR (`rom.c:222-224`). The design's test row said `NULL`; the
  test checks the clamp. The header and data-structure bounds checks (`rom.c:99-201`)
  guard reads past the mapping, which the host harness can't see, so they are kept as
  Linux's unchanged lines (the block check) and the planted ROM bug removes the clamp
  instead, which a test does see.
- **The bridge-write warning is once per boot** (`WARN_ONCE`, as designed). The planted
  L1 substate bug is caught by the card's own L1 substate registers being restored, which
  the layer leaves alone (item 4), not by the warning.
- **amdgpu's save of the switch's ports** (`amdgpu_device.c:6416-6447`) is reads only:
  bridges get save buffers, and the test saves and stores both ports as amdgpu does.
- **The lookups' list** (`sAll`) is under the devices' lock; searches run in the probe,
  under the bind lock, as removals do.
- **Results:** `test_pci_state` 213 checks, `test_pci` 156, 0 failures; the whole suite
  once (before the switch-port check was added to `test_pci_state`, which was then rerun
  alone), 28 host tests and the generator script, 0 failures. Three planted bugs, caught:
  a bridge's config write let through, the ROM size not clamped to the BAR, L1 substates
  recorded. The VM build (§7). The desktop restarted during the first VM build, with the
  VM running; the build was rerun after, and the VM's syslog showed no file system error.
  Nothing of this step has run on RenkuOS or the card (§11).

*Not in this step:* the platform's parts of these calls (ACPI companions, ATRM, VFCT, the
VGA arbiter: part 4); MSI rewriting after a reset (§11); power changes and resets
(outside M1).

#### 3.18.4 Part 4: the platform

What amdgpu asks of the machine around the card: ACPI, DMI, the backlight, platform devices,
components, IRQ domains, the VGA arbiter, the firmware framebuffer's handover and the power
notifiers. On the VM's census after part 3 (§7) it stops few files directly (`dmi.h` 4,
`backlight.h` 3, `platform_device.h` 2, `aperture.h` 2, `acpi/video.h` 2), but the files it
stops are amdgpu's own start: `amdgpu_device.c`, `amdgpu_bios.c`, `amdgpu_acpi.c`.

**What the ported code uses** (`tools/header-uses.py`, and the compiled files that name
each call):
- **ACPI:** `amdgpu_bios.c` (ATRM and the VFCT table), `amdgpu_acpi.c` (ATIF, ATCS, the
  XCC lookup, the ACPI notifier), `amdgpu_dm_helpers.c` (an EDID from ACPI),
  `drm_sysfs.c` (an ACPI bus type for connectors), and `acpi/video.h` in
  `amdgpu_dm_backlight.c` and `atombios_encoders.c`. From ACPICA's headers: `acpi_object`,
  `acpi_buffer`, `acpi_object_list`, `ACPI_ALLOCATE_BUFFER`, `ACPI_FREE`, the status codes;
  from `acpi_bus.h`: `struct acpi_device`, `acpi_evaluate_integer`,
  `acpi_evaluate_dsm_typed`, `acpi_dev_get_first_match_dev`, `register_acpi_notifier`,
  `register_acpi_bus_type`; from `linux/acpi.h`: `ACPI_COMPANION`, `ACPI_HANDLE`,
  `acpi_device_handle`, `to_acpi_device_node`, `acpi_handle_debug`.
- **The VGA arbiter and the handover:** `vga_client_register` (`amdgpu_device.c`),
  `vga_default_device` (`amdgpu_bios.c`, `drivers/video/aperture.c`),
  `aperture_remove_conflicting_pci_devices` (`amdgpu_device.c`), and Linux's
  `drivers/video/aperture.c`, which the port compiles.
- **The rest:** `register_pm_notifier` (`amdgpu_device.c`); the backlight class
  (`atombios_encoders.c`, `amdgpu_dm_backlight.c`, `drm_dp_helper.c`);
  `platform_device_register_simple` (`amdxcp`); `component_add` (`amdgpu_dm_audio.c`,
  `drm_sysfs.c`); the IRQ domain calls (`amdgpu_irq.c`); DMI (`amdgpu_dm_quirks.c`,
  `drm_panel_orientation_quirks.c`, `drm_panel_backlight_quirks.c`, `amdgpu_vcn.c`).
- **Off in the port, as in Linux's build:** `DRM_AMD_ACP`, `DRM_AMD_ISP` (the IRQ domains'
  users besides older IH versions), `VGA_SWITCHEROO`, `AMD_PMC`. **Off in the port only:**
  `DMI` (RenkuOS's SMBIOS access unread, `port-config.tsv`), `PM`, `SUSPEND`, `PM_SLEEP`.

**Part 4 is built in three steps,** each designed here before it is built, with a VM build
after each:
1. **ACPI** (below): tables, methods, handles, the card's companion, the ACPI notifier and
   bus types, `acpi/video.h`.
2. **The screen:** the VGA arbiter, `aperture.c`'s handover, the legacy VGA console, and R8
   §8's two jobs (the kernel console, and app_server's use of the `framebuffer` device).
3. **The rest:** DMI (with RenkuOS's SMBIOS module, `headers/private/drivers/smbios.h`, which
   matches vendor and product only), the backlight class, platform devices, components,
   IRQ domains and the power notifiers.

**Threats for the whole part** (AGENTS.md §9). No program reaches any of it in M1: the
control node starts and stops amdgpu (§4.1), and nothing of part 4 is published. The ACPI
methods evaluated are firmware code, run by RenkuOS's ACPICA in the kernel, as on Linux;
only amdgpu chooses them (ATRM, ATIF, ATCS, `_DSM` and `_PXM` for XCC), never a program.
What they and the tables return is firmware data, which amdgpu parses with its own checks,
kept (VFCT: `amdgpu_bios.c:431-452`). Step 2 adds its own threats (the console and
app_server's device).

##### Step 1: ACPI

**RenkuOS's side** (`renkuos-source`):
- **The ACPI module** (`headers/os/drivers/ACPI.h:181-300`, `B_ACPI_MODULE_NAME`):
  `get_table`, `get_handle`, `get_name`, `evaluate_method`, `get_device`, and the
  namespace walks. Its ACPICA is release 20260408 (`acpica/include/acpixf.h:49`), the same as
  Linux 7.3's (`include/acpi/acpixf.h:15`), so `union acpi_object`, `struct
  acpi_object_list` and `struct acpi_buffer` have one layout on both sides (`actypes.h`;
  RenkuOS's own copies, `ACPI.h:86-140`, match them).
- **Tables:** `get_table` is ACPICA's `AcpiGetTable` (`bus_managers/acpi/BusManager.cpp:
  853-858`), which validates (maps) the table and counts the validation
  (`tbutils.c`, `AcpiTbGetTable`). The module has no put: RenkuOS's users keep the table
  mapped (`radeon_hd/radeon_hd.cpp:65`, the VFCT table, the same as amdgpu reads).
- **Methods:** `evaluate_method` passes the caller's buffer straight to
  `AcpiEvaluateObject` (`BusManager.cpp:719-731`). With `ACPI_ALLOCATE_BUFFER`, ACPICA
  allocates the result with `AcpiOsAllocate` (`utalloc.c:369-377`), which is RenkuOS's
  `malloc` (`ACPICAHaiku.cpp:588-593`), and lays the whole result out in that one block:
  package elements, strings and buffers point inside it (`utcopy.c:414-451`). Every
  failure comes back as `B_ERROR`: ACPICA's code is dropped (`:712`).
- **ACPI devices in the device manager:** the module registers a node for each present
  device (and walks into absent but functioning ones), with its path, `_HID`, `_CID`, `_UID`
  and `_ADR` (`Module.cpp:124-287`; `ACPI.h:315-321`). RenkuOS's x86 PCI controller finds the
  PCI root that way, by `_HID` `PNP0A08` (`busses/pci/x86/X86PCIController.cpp:357-365`).
  `get_device(hid, index, …)` is ACPICA's `AcpiGetDevices`, which matches `_HID` or `_CID`
  of present devices (`BusManager.cpp:553-568`).

**Linux's rules** (`linux-7.3`):
- `acpi_get_table`, `acpi_put_table`, `acpi_evaluate_object`, `acpi_get_handle` and
  `acpi_get_name` are ACPICA's (`include/acpi/acpixf.h`). `acpi_evaluate_integer` passes a
  one-object buffer of its own and checks the type (`drivers/acpi/utils.c:246-275`);
  `acpi_evaluate_dsm` and `acpi_check_dsm` build `_DSM`'s four arguments (`:770-808`,
  `:821-850`). Linux frees an `ACPI_ALLOCATE_BUFFER` result with `kfree` (`ACPI_FREE`).
- **The companion of a PCI device** is set when the device is added
  (`drivers/pci/pci-acpi.c:946-951`): the child of the parent bridge's companion whose `_ADR`
  is the device's slot and function (`:1318-1359`). If more than one child has that address,
  `drivers/acpi/glue.c:91-185` scores them by `_STA`, `_HID` and children, which its own
  comments call best effort beyond the specification. The root bus's companion is the PCI
  root, a device with `_HID` or `_CID` `PNP0A03` (`drivers/acpi/pci_root.c:43-44`). A match on
  the root bus with a valid `_HID` and address 0 is dropped (`pci-acpi.c:1352-1359`).
- **The ACPI notifier** is a blocking chain (`drivers/acpi/event.c:25-50`) called by ACPI's
  own drivers (video bus, AC adapter) with their events; amdgpu takes ATIF's requests and
  power-source changes from it (`amdgpu_acpi.c:1265-1283`).
- **amdgpu's order:** `amdgpu_acpi_detect` runs in the module's init, before
  `pci_register_driver` (`amdgpu_drv.c:3206`, `:3220`), and looks for ATIF and ATCS under the
  companions of the display-class devices that already exist (`amdgpu_acpi.c:1456-1468`).
  On Linux the PCI core added them long before.

**What reaches this card, read from the source:**
- **VFCT:** on Linux the VBIOS came from it (R3 §1.4; "Fetched VBIOS from VFCT" in the log),
  after ATRM, tried first, gave nothing (`amdgpu_bios.c:521-531`).
- **ATIF:** backlight capabilities and the firmware's notifications (`amdgpu_acpi.c:148-527`), laptop interfaces. **ATCS:** its performance request is called only by the older
  `smu7` power code (`smu7_hwmgr.c:4304`, `:4311`, `:4547`); its smart-shift call needs ATCS's
  power-shift function (`amdgpu_acpi.c:794-870`). Whether this machine's firmware has
  either, and a companion for the card, is not known (§11).
- **XCC** (`amdgpu_acpi.c:1143-1204`): MI300's partitions, found by `_HID`. On this machine
  the first lookup finds nothing and the walk stops.
- **The EDID from ACPI** only for LVDS and eDP connectors (`amdgpu_dm_helpers.c:1096-1102`);
  this card has neither.
- **S3 and S0ix queries** are compiled out with `SUSPEND` off (`amdgpu_acpi.c`, the
  `CONFIG_SUSPEND` block ending at `:1588`); `acpi_gbl_FADT` isn't needed.
- **`drm_sysfs.c`'s bus type** finds a connector's companion from its `fwnode`
  (`drm_sysfs.c:66-92`), which no compiled file sets (only `drm_connector.c:812` clears it).

**The design:**
1. **Headers.** ACPICA's headers are taken unchanged from Linux: `acpi/acpi.h` and what it
   includes, 25 headers (`tools/header-closure.py`): ACPICA's own, x86's `asm/acenv.h` with
   four small asm headers, and `linux/mem_encrypt.h`. The layer's `linux/acpi.h` stays its
   own (Linux's brings 201 headers, §3.18.2), now including `<acpi/acpi.h>` and adding the
   names above as Linux defines them. `acpi/acpi_bus.h` is the layer's own if taking it
   whole costs more than its few names (the closure decides, at build). `acpi/video.h` is
   taken unchanged with `ACPI_VIDEO` off (a new `port-config.tsv` row; Linux's build has
   it on, `.config:586`): RenkuOS has no ACPI video bus driver, and the
   header's stubs answer native backlight and no ACPI EDID (`video.h:92-119`), which on
   this card is Linux's answer too (above).
2. **The module.** The layer takes RenkuOS's ACPI module at its start and puts it at its
   stop, as `radeon_hd` takes it (`get_module`, `radeon_hd.cpp:58`). On a machine without it, every
   call below fails (`AE_NOT_EXIST` for tables and handles, `AE_ERROR` otherwise), and
   amdgpu goes on to the VBIOS's other sources (`amdgpu_bios.c:533-577`).
3. **Tables:** `acpi_get_table` over `get_table`: `AE_OK` or `AE_NOT_FOUND`.
   `acpi_put_table` does nothing: the table stays mapped, as for RenkuOS's other users. Each
   amdgpu start adds one to the table's validation count, which ACPICA stops at 65,535 with
   one warning (RenkuOS's `acpica/include/actbl.h:425`, `AcpiTbGetTable`); the table stays valid either way.
4. **Methods:** `acpi_evaluate_object` over `evaluate_method`.
   - A caller's own buffer is passed through (`acpi_evaluate_integer`'s, `utils.c:258-260`;
     `acpi_get_name`'s).
   - With `ACPI_ALLOCATE_BUFFER`, ACPICA's block is copied whole into a `kmalloc` block,
     every pointer inside the copy is moved by the same offset, and ACPICA's block is freed
     with RenkuOS's `free`. So amdgpu's `kfree` and `ACPI_FREE` free a block of the layer's
     (`slab.c:465-482` refuses any other). Before moving a pointer, the layer checks that
     the old one lies inside ACPICA's block, with the object it points to. One that
     doesn't is refused: a warning, nothing returned, `AE_ERROR`.
   - The status: `B_OK` is `AE_OK`, anything else `AE_ERROR`, since the module drops
     ACPICA's code. The one caller that tests a code (`amdgpu_acpi.c:569`, ATCS) returns
     the buffer's pointer either way, NULL after a failure.
   - `acpi_get_handle` and `acpi_get_name` over the module's calls; `acpi_evaluate_integer`,
     `acpi_evaluate_dsm`, `acpi_evaluate_dsm_typed` and `acpi_check_dsm` are Linux's
     (`utils.c`), as marked blocks; `acpi_format_exception` is ACPICA's
     (`drivers/acpi/acpica/utexcep.c`) over `acexcep.h`'s name table.
5. **The card's companion, found the RenkuOS way with Linux's rules.** When the card is
   added (item 7), the layer looks in the device manager's ACPI nodes:
   - the PCI root: the one node whose `_HID` or `_CID` is `PNP0A03`. None, no companion.
     More than one, no companion, with a log line: telling roots apart needs their bus
     ranges (`_CRS`, then `_BBN`, `pci_root.c`), which a machine with one root doesn't;
   - then down the bridges step 4 found (§3.18.3), and last the card: the child node whose
     `_ADR` is the device's slot and function (`pci-acpi.c:1338-1341`). One, it is taken.
     None, no companion, as on Linux when the firmware describes none. More than one: no
     companion, with a warning, instead of Linux's scoring (the specification makes `_ADR`
     unique among siblings; the layer doesn't guess which one the firmware meant);
   - the root-bus rule (`pci-acpi.c:1352-1359`) is kept.

   The companion is the layer's `struct acpi_device` (the handle, the path, a reference
   count and a `fwnode_handle` with ACPI's ops), set as the card's `fwnode` and put when
   the card is released. Only the card gets one: amdgpu asks only for display-class
   devices (`amdgpu_bios.c:325-331`, `amdgpu_acpi.c:1462-1468`). `pci_pr3_present` stays
   false (§3.18.3 item 8): it matters only for runtime power management, off.
6. **XCC:** `acpi_dev_get_first_match_dev` over `get_device(hid, 0, …)`, which matches
   `_HID` and `_CID` of present devices, as Linux's match does (`utils.c:913-933`); a `_UID`
   or `_HRV` to match is refused with a warning (no caller passes one). `acpi_dev_put`
   frees the `acpi_device`.
7. **The card is added before amdgpu's init, as on Linux.** `renku_pci_bind` is split:
   - `renku_pci_add` reserves the card and makes its bridges, its `pci_dev`, its INTx entry
     and its companion (§3.18.3 step 1's bind, less the probe);
   - `renku_layer_start` takes the card's `renku_pci_info` and adds it after the PCI core
     and before the modules start (`start.c`), so `amdgpu_acpi_detect` finds it;
   - `renku_pci_bind` then probes the added card, as before; `renku_pci_unbind` unbinds it,
     and `renku_layer_stop` removes it after the modules stop.
   The layer test (§4.4) passes no card.
8. **The ACPI notifier and bus types:** `register_acpi_notifier` and its pair are Linux's
   (`event.c:41-50`) over Linux's blocking chain (`kernel/notifier.c:17-96`, `:249-385`), as
   marked blocks. On RenkuOS nothing calls the chain: no ATIF request and no power-source
   change reaches amdgpu (§11). `register_acpi_bus_type` and its pair are Linux's list
   (`glue.c:26-59`); the layer's `device_add` doesn't consult it, which gives the same
   answer as Linux for every compiled connector (no `fwnode`, above).

**Licences:** ACPICA's headers are BSD-3-Clause OR GPL-2.0, as each says
(`include/acpi/platform/acenvex.h:1`), taken unchanged; the marked blocks keep their files'
licences and credits. As built: `acpi.c` is MIT for the layer's own lines,
GPL-2.0-or-later for `utils.c`'s, GPL-2.0 for `event.c`'s and `core.c`'s, GPL-2.0-only for
`glue.c`'s, `property.c`'s and `notifier.c`'s, and BSD-3-Clause OR GPL-2.0 for
`utexcep.c`'s, each as its file's SPDX line says, with their authors in the header. The
layer's `linux/acpi.h` is MIT with Linux's GPL-2.0-or-later lines; `asm/acenv.h` MIT with
Linux's GPL-2.0-only lines; `renku/acpi.cpp` MIT. Taken whole: `acpi_bus.h`
GPL-2.0-or-later, `uuid.h` GPL-2.0-only, `video.h` GPL-2.0.

**Tests (host, lighter, §9),** with a fake ACPI module and a fake device manager tree:
- a result with a package holding a string and a buffer comes back in one `kmalloc` block
  with its pointers moved, and `kfree` frees it; ACPICA's block is freed;
- **planted:** a result with a pointer outside ACPICA's block is refused (the safety rule
  of item 4);
- the companion: one match taken through root port, switch and card; none; two
  children with the card's address give none and a warning; two roots give none;
- a table's get and put; `acpi_evaluate_integer` with a buffer of its own; the notifier
  called once registered, not after unregistering;
- `amdgpu_acpi_detect`'s view: a display-class device exists after `renku_pci_add`.

*Not in this step:* the screen (step 2), the rest (step 3); ACPI events into the notifier
(§11).

**As built, step 1 (2026-12-08).** What the build showed, and what it changed:
- **The taken headers:** ACPICA's 20 headers under `include/acpi/` (`acpi.h`, `acnames.h`,
  `actypes.h`, `acexcep.h`, `actbl.h` to `actbl3.h`, `acrestyp.h`, `acoutput.h`,
  `acpiosxf.h`, `acpixf.h`, `acconfig.h`, `acbuffer.h`, and `platform/`'s `acenv.h`,
  `acenvex.h`, `acgcc.h`, `acgccex.h`, `aclinux.h`, `aclinuxex.h`), `include/acpi/video.h`,
  and `include/acpi/acpi_bus.h` and `include/linux/uuid.h` whole.
- **x86's `asm/acenv.h` is the layer's own,** with Linux's lines 30-52 (the global lock and
  the math macros) as a marked block. Linux's cache flush before a sleep state is left out:
  it is `wbinvd` through `asm/special_insns.h` and the kernel's alternatives
  (`ALTERNATIVE_2`), which the layer doesn't have. ACPICA's empty default stands
  (`include/acpi/platform/acenv.h:263-264`), and nothing here enters a sleep state. So
  `special_insns.h`, `nops.h`, both `processor-flags.h` and `mem_encrypt.h` are not taken.
- **The layer's own:** `acpi_format_exception` (over the marked
  `acpica/utexcep.c:65-123`); the companion's `fwnode` ops are empty (no connector sets a
  `fwnode`, above).
- **`acpi_notifier_call_chain` is not taken** (`event.c:27-39`); only the chain's head and
  `register_acpi_notifier`'s pair are (`event.c:24-25`, `:41-51`), as item 8 says. It
  needs `strscpy`, and the layer has no `lib/string.c` yet (§3.16.1). Nothing calls it on
  RenkuOS.
- **`acpi_get_name`'s length:** ACPICA's path size already counts the NUL
  (`nsnames.c:346`, RenkuOS's ACPICA), so the copy's length is `strlen + 1`, not size + 1.
- **New option rows:** `ACPI_DEBUG` n (Linux's x86 default y), `ACPI_DEBUGGER` n,
  `ACPI_REDUCED_HARDWARE_ONLY` n, `ACPI_VIDEO` n, `ACPI_SLEEP` n,
  `ACPI_SYSTEM_POWER_STATES_SUPPORT` n, `X86_ANDROID_TABLETS` n, `DEBUG_NOTIFIERS` n
  (`notifier.c:77-83`).
- **Reference:** `drivers/acpi` was added to the linux-7.3 sparse clone (SOURCES.md).
- **The PCI tests** add, then bind (`fake_pci.h`'s `test_pci_bind`, which removes the card
  if either fails), and unbind, then remove. Unregistering amdgpu's driver now unbinds the
  card and leaves it added, as on Linux; `test_pci` checks that, then removes it.
- **The host tests** link `acpi.o` with the PCI objects, with `fake_acpi.c` as RenkuOS's
  side. The device manager's search (`renku/acpi.cpp`) is RenkuOS code; the fake sets its
  result, so the search itself is compiled (`tools/renkuos-syntax-check.sh`, the VM
  build) but not run yet. It runs with the layer test on the AMD machine.

##### Step 2: the screen (designed 2026-12-12, revised the same day)

**What the ported code asks:**
- `aperture_remove_conflicting_pci_devices`, in `amdgpu_device_init` after the IP blocks'
  early init and before any block's software init, for VGA and display-other cards
  (`amdgpu_device.c:3962-3972`);
- `vga_client_register` with `amdgpu_device_vga_set_decode` for a VGA-class card, and its
  unregister at the end (`:4197-4202`, `:4377-4378`; the callback, `:1438-1449`);
- `vga_default_device`, which only orders the VBIOS sources tried after ATRM and VFCT
  (`amdgpu_bios.c:513-519`, `:539-557`);
- Linux's `drivers/video/aperture.c`, compiled (above), which calls `sysfb_disable`,
  `vga_default_device` and `vga_remove_vgacon`.

**Linux's rules** (`linux-7.3`; options from the Linux build's `.config`):
- **Aperture owners:** `aperture.c` keeps a list of the ranges generic drivers own, each
  with a detach hook (`aperture.c:141-198`). `aperture_remove_conflicting_pci_devices`
  calls `sysfb_disable` for the card, detaches every owner overlapping one of its memory
  BARs and, for the default VGA device, the legacy VGA range and the VGA console
  (`:347-373`, `:325-333`). Only generic drivers acquire a range
  (`devm_aperture_acquire_for_platform_device`, `:239-245`). None is compiled in the port,
  so the list stays empty.
- **sysfb** is the framebuffer the system firmware set up. `sysfb_disable(dev)` unregisters
  its device, and keeps one from being registered later, when `dev` is NULL or its parent
  (`drivers/firmware/sysfb.c:55-79`). The parent is the display-class PCI device with a
  memory BAR that holds the framebuffer (`:124-140`; `drivers/video/screen_info_pci.c:116-157`).
  Only generic framebuffer drivers select `SYSFB` (`drivers/firmware/Kconfig:205-208`), and
  all are off in Linux's build (`.config:1623`, `:3416-3418`, `:3437`). So there
  `sysfb_disable` is the empty stub (`include/linux/sysfb.h:75-91`).
- **The VGA arbiter** (`VGA_ARB` y, `.config:1492-1493`) keeps a record per VGA-class device
  (`drivers/pci/vgaarb.c:736-818`). The default device is, in order: the one holding the
  firmware framebuffer; the first that owns the legacy VGA ranges (I/O and memory decoding
  on, and every bridge above it forwarding VGA); an integrated GPU with either decoding on;
  the first discrete one with either on (`:566-662`). `vga_client_register` only stores the
  callback (`:958-972`). The arbiter calls the callbacks only once it has been used by a
  `vga_get` (`:198-208`, `:446`, `:516`, `:1452-1472`). Nothing in the port calls `vga_get`;
  its other users are programs, through `/dev/vga_arbiter` (`:1520-1543`).
- **The VGA console** (`VGA_CONSOLE` and `DUMMY_CONSOLE` y, `.config:3467-3468`):
  `vga_remove_vgacon` hands the consoles to the dummy console when the card is the default
  device (`vgaarb.c:157-191`). With `FB` and `DRM_FBDEV_EMULATION` off (`.config:3437`,
  `:3337`), amdgpu gives Linux no console in their place. After the handover the screen
  shows nothing until a display server sets a mode.

**What amdgpu keeps of the firmware framebuffer's memory on this card: nothing.** GMC 12
reports a pre-OS framebuffer of size 0 (`gmc_v12_0.c:551-554`), so
`amdgpu_gmc_init_vga_resv_regions` reserves no VRAM for it (`amdgpu_gmc.c:1095-1118`). From
the memory controller's start, stage A (§6.1), all of VRAM is amdgpu's to place buffers in,
its GART table and page tables included. This corrects §6.3, which said the old picture's
writers harm nothing.

**RenkuOS's side** (`renkuos-source`; *seen* on the AMD machine at hrev60072+2416, 2026-12-12):
- **The kernel console** maps the firmware framebuffer as the kernel area "frame buffer",
  cloneable (`src/system/kernel/debug/frame_buffer_console.cpp:491-518`), and publishes its
  record as the boot item `frame_buffer/v1` (`:521-522`). *Seen:* protection 0x130 (kernel
  read and write, `B_CLONEABLE_AREA`), 0x1fa4000 bytes. Any team can clone it by name
  (R9 §4.2). The on-screen kernel debugger draws only through this console
  (`debug/blue_screen.cpp:597-608`).
- **`frame_buffer_update`** points the console at another kernel mapping; address 0
  restores the boot mapping (`:425-466`, `:433-437`). Programs reach it through
  `_kern_frame_buffer_update`, which refuses only a user address and a caller that isn't
  root (`:564-573`), and every program is root (R9 §4.1). app_server calls it at each mode
  set and page flip (`src/servers/app/drawing/interface/local/AccelerantHWInterface.cpp:700-711`,
  `:1641-1644`).
- **The `framebuffer` driver** loads when the boot loader gave a framebuffer and no VESA
  modes (`src/add-ons/kernel/drivers/graphics/framebuffer/driver.cpp:51-60`). At its first
  open it maps the framebuffer again, as "framebuffer buffer", and points the console at it
  (`framebuffer.cpp:53-88`, `:96-139`). `VESA_CLONE_FRAME_BUFFER` clones that area into the
  caller (`device.cpp:117-126`). At the last close it nulls the clones, points the console
  back at the boot mapping and deletes its own (`framebuffer.cpp:142-152`). The `vesa`
  driver does the same (`drivers/graphics/vesa/vesa.cpp:321-351`, `:479-484`).
  *Seen:* `/dev/graphics` holds only `framebuffer`; the kernel has "framebuffer buffer"
  (0x2033), and app_server (team 130) "cloned framebuffer", read-write, 0x2133. That is
  cloneable: app_server makes the screen's area cloneable for a `BDirectWindow`
  (`src/servers/app/DirectWindowInfo.cpp:96-113`). An earlier reading the same day showed
  0x2033; what changed it was not read.
- **app_server** opens the `framebuffer` device only when no other graphics device's
  accelerant loads (`AccelerantHWInterface.cpp:245-262`, `:296-317`), and keeps the device
  it opened (R8 §1.2).
- **Revoking a mapping:** `vm_change_clones_to_null_areas` moves every other area on the
  same cache to a null cache (`src/system/kernel/vm/vm.cpp:3054-3073`), as the vesa,
  framebuffer and hyperv drivers do. A later access faults (`VMCache.cpp:1471-1475`;
  `vm.cpp:4510`), so a program still drawing there crashes. The kernel exports no call
  that moves clones to ordinary memory instead (`headers/private/kernel/vm/vm.h:114`).
- **The kernel comes only from the system package:** the boot loader opens
  `kernel_x86_64` in the system directory (`src/system/boot/loader/loader.cpp:39-46`,
  `:72-84`). So a changed kernel can't be tested as a non-packaged add-on (AGENTS.md §6).
  The EFI loader always passes the GOP framebuffer when there is one; no boot choice
  leaves it out (`src/system/boot/platform/efi/video.cpp:199-263`).
- **No VGA text console in use:** the `vga_text` module ships
  (`build/jam/packages/Haiku:86`; `src/add-ons/kernel/console/vga_text/vga_text.c:155-166`),
  but nothing in `src/` or `headers/` loads it.

**Threats (AGENTS.md §9).** Once amdgpu has started its memory controller, every CPU write
into the firmware framebuffer lands in memory amdgpu may have given to its GART table or
page tables, which steer the GPU's DMA. A program that writes there could make the GPU read
or write any system memory: R9's T4 by another road. The writers are:
- app_server, through its clone;
- any team, by cloning "frame buffer" or "cloned framebuffer" by name;
- the kernel console, after any program's `_kern_frame_buffer_update(0)`, and the debugger;
- a new open of `/dev/graphics/framebuffer`, which maps it again.

A corrupted picture is the mild outcome. So from the memory controller's start, nothing of
amdgpu's may lie under any of those mappings: either every mapping is revoked and kept from
coming back, or amdgpu keeps its buffers out of that memory.

**RenkuOS already chose the second, and so does Linux on the earlier GMC versions.**
radeon_hd's render node starts its VRAM allocator above "the boot frame buffer, which the
kernel debugger's frame buffer console keeps drawing into"
(`src/add-ons/kernel/drivers/graphics/radeon_hd/render_node.cpp:274-298`, `:341-355`). amdgpu on GMC 9 to 11 reserves the pre-OS framebuffer from VRAM offset 0, its
size read from the display's registers (`gmc_v11_0.c:515-535`; `amdgpu_gmc.c:1095-1118`), as
"pre-OS scanout buffers to avoid display artifacts while transitioning between pre-OS and
driver" (`amdgpu_ttm.c:1801-1806`). The reservation is made right after the VRAM manager
starts and before anything is allocated (`amdgpu_ttm.c:2145`, `:2168-2172`; then
`amdgpu_bo_init` and the GART table, `gmc_v12_0.c:939`, `:943`), and released only in
`amdgpu_ttm_fini` (`amdgpu_ttm.c:2300-2303`), so it lasts amdgpu's whole life. Why GMC 12
returns 0 is not known: neither Linux clone here has the history.

**The design** (revised the same day, after reading radeon_hd's render node):
1. **The VGA arbiter is the layer's own,** with Linux's calls and rules for the card the
   layer adds (step 1, item 7). Neither `/dev/vga_arbiter` nor `vga_get`'s locking is
   offered: nothing in the port calls them.
   - `vga_default_device` returns the card if the boot framebuffer (the boot item's
     physical address and size) lies inside one of its memory BARs: Linux's first rule.
     Otherwise it returns the card if the card owns the legacy VGA ranges: its command
     register has I/O and memory decoding on, and every bridge above it (made in part 3,
     step 4) forwards VGA. That is the second rule. Otherwise it returns NULL, with a log
     line. Linux's last two rules compare every VGA device in the machine, which the layer
     doesn't add. NULL only changes the order of the VBIOS sources after VFCT (above).
   - `vga_client_register` stores the callback on the card's record, and returns `-ENODEV`
     for any other device (`vgaarb.c:958-972`). No callback is ever called, as on Linux
     while nothing uses the arbiter.
   - `vga_remove_vgacon` returns 0: no VGA console is in use on RenkuOS (above). That is
     Linux's answer without `VGA_CONSOLE` (`vgaarb.c:157-161`).
2. **`aperture.c` stays Linux's, unchanged, and `SYSFB` stays off, as in Linux's build;**
   `sysfb_disable` is Linux's empty stub. Nothing is detached: the `framebuffer` driver,
   app_server and the kernel console keep the old picture, which item 3 keeps out of
   amdgpu's memory.
3. **amdgpu keeps the boot framebuffer's VRAM reserved: patch 0001,** the port's first
   (`patches/`, one per reason). `amdgpu_gmc_init_vga_resv_regions` takes the larger of the
   GMC's own pre-OS size and `renku_boot_framebuffer_end(pdev)`, a layer call. That is the
   end, as an offset into VRAM, of the boot framebuffer if it lies wholly inside BAR 0,
   VRAM's CPU window (`gmc.aper_base`), and 0 otherwise. The framebuffer's size is the
   larger of the boot area's size, which is the GOP's whole `FrameBufferSize`
   (`efi/video.cpp:301-304`; `frame_buffer_console.cpp:499-501`), and bytes per row times
   height; the boot item carries no size. The region runs from offset 0, as Linux's
   (`amdgpu_gmc.c:1108-1118`) and radeon_hd's do. It applies to every GMC version, not
   only 12: a GOP framebuffer the registers don't describe is still covered.
4. **The layer refuses to bind a card that holds the boot framebuffer when item 3 can't
   cover it,** with a log line, before amdgpu's probe. That is when the framebuffer
   overlaps one of the card's memory BARs but:
   - doesn't lie wholly inside BAR 0;
   - ends at 4 GiB or beyond (the size is an `unsigned`);
   - or ends within 8 MiB of the VRAM's size, where amdgpu drops the reservation
     (`amdgpu_gmc.c:1106-1107`).
5. **What it gives:** from amdgpu's start until its display block starts, the picture,
   app_server and the on-screen debugger keep working. Nothing of amdgpu's lies under their
   mappings, so the threats above are met without revoking anything, and without a
   RenkuOS change. A program writing into the reserved memory changes only the old
   picture. When the display block starts it blanks the screen (§6.3). The display path,
   built before the next run (below), brings the picture back through amdgpu, and points
   the kernel console at amdgpu's screen.

**How a patch is applied** is designed with it: `linux/` stays unchanged and checked
against `manifest.tsv`; the build compiles a patched copy, and refuses a patch that
doesn't apply cleanly.

**Decided by the person (2026-12-12):**
- **Option B of the first version of this step** (a RenkuOS change, revoking the
  mappings), in the person's words: "renkuos pr, test early. the test code will be removed
  once the pr is merged. but before doing the pr make the changes so i can test that it
  actually works", and the same "in the future if the need arises". This stands for any
  RenkuOS change the driver needs: it is built and tested on the AMD machine as a test
  system package (its rollback state noted first) before any pull request, the person's
  standing exception to AGENTS.md §6 for kernel changes. Drivers under test stay
  non-packaged. The revised design above needs no RenkuOS change for this step.
- **app_server is kept alive:** the revised design keeps it alive without a new kernel
  call, as nothing is revoked.
- **No machine run that only leaves a black screen:** "it would be better to implement
  everything first so this doesn't happen ... then i can test", "that way i can have a
  working gpu driver then submit however many pr's are needed", and "a well researched
  plan from the sources should work and if there are any bugs we can fix them". So the
  next machine run of amdgpu is the whole path: amdgpu's start, and the picture back
  through amdgpu's display (R8; M2's display path is built before that run). §6.1's stage
  masks stay, to find where a failed full run stopped, not as the plan. The pull requests
  are split after it works.

**Licences:** the layer's arbiter is MIT. It follows `vgaarb.c` (MIT, Benjamin
Herrenschmidt, Paulo R. Zanoni, Tiago Vignatti); any line taken from it keeps its licence
and authors. `aperture.c` is MIT, as already taken. Patch 0001 changes `amdgpu_gmc.c`
(MIT) and is MIT.

**Tests (host, lighter, §9):**
- the default device: the framebuffer inside a BAR; outside every BAR with the legacy
  ranges owned; with a bridge that doesn't forward VGA, NULL; no boot framebuffer;
- `vga_client_register` for the card and for another device;
- `renku_boot_framebuffer_end`: inside BAR 0 at offset 0 and higher up; the boot area
  larger than bytes per row times height; outside every BAR, 0;
- **planted:** a card whose boot framebuffer item 3 can't cover isn't bound, for each of
  item 4's three cases (the safety rule).

##### Step 3, as built (2026-12-13), with the link's other decisions

Built during the whole-add-on link (plan, phase 1), each from Linux's code in marked
blocks where it applies. What a program can reach: none of it; no node is published.

- **DMI** (`dmi.c`, `renku/smbios.cpp`): over RenkuOS's SMBIOS module, which compares the
  system vendor and product as whole strings (`generic/smbios/smbios.cpp:101-124`) and
  hands out no strings. A table row matches only if its fields are those two; Linux compares
  `DMI_MATCH` rows as substrings (`dmi_scan.c:864-873`), so here a quirk can be missed,
  never misapplied. amdgpu's display quirks use exactly those fields
  (`amdgpu_dm_quirks.c:55-150`). `dmi_get_system_info` answers NULL. *Possible
  improvement:* a string getter in the SMBIOS module (a RenkuOS change).
- **Platform devices** (`platform.c`): no platform bus; for amdxcp's partitions only.
  Resources and firmware nodes are refused with `-EOPNOTSUPP`.
- **IRQ domains** (`irqdomain.c`): a linear domain is made and removed (the IH blocks
  before `ih_v7_0` create one); mappings are refused, since only ACP and the ISP map sources
  and both are off.
- **`irq_work`** (`irq_work.c`): run in a `system_highpri_wq` worker, as PREEMPT_RT runs
  non-hard work (`kernel/irq_work.c:240-244`); Linux's claim and run flags kept.
- **hwmon** (`hwmon.c`): the device registered as Linux does; no class, no files.
- **Shrinkers** (`shrinker.c`): registered, **not yet called.** TTM's pool keeps its freed
  pages until TTM finishes. To connect at M3: RenkuOS's low-resource manager
  (`low_resource_manager.h:33-48`).
- **Device links:** never made (no PM); NULL is Linux's failure answer (`core.c:802-804`).
- **Firmware properties** (`property.c`): Linux's, over the ACPI companion's empty
  operations: every property is absent.
- **Files** (`vfs.c`, `chrdev.c`): Linux's pseudo file systems and files, as DRM, dma-buf,
  `sync_file` and TTM use them; the last `fput` runs `__fput` on the system workqueue, as
  Linux does for a kernel thread's files (`fs/file_table.c:572-584`). **No file descriptors
  yet:** `get_unused_fd_flags` fails with `-EOPNOTSUPP`, so every ioctl that would make one
  fails closed until the display node of plan phase 3 and its R9 note.
- **Power notifiers:** Linux's `!CONFIG_PM_SLEEP` stubs (`suspend.h:490-522`): never called, as §4.2 says.
- **`orderly_poweroff`**, which SMU 14's software thermal shutdown calls, really shuts the
  machine down: a work item calls `system_shutdown` (`kernel.h:103`). `emergency_restart`
  reboots.
- **`get_random_bytes`** is `secure_random_value` (`util/Random.h`), which is not a CSPRNG.
  Its callers here are GUIDs and a DisplayPort MST nonce; nothing keyed.
- **`boot_cpu_data`** from CPUID, as `arch/x86/kernel/cpu/common.c` fills it;
  `x86_match_cpu` never matches a row that needs more than vendor, family and model.
- **`kernel_fpu_begin`/`end`** over `generic/gpu`'s `fpu_begin`/`fpu_end`, nesting per CPU.
- **`iomem_resource`** holds RAM and the card's memory BARs. `drm_need_swiotlb` walks it
  for the highest address (`drm_cache.c:204-207`), which `gmc_v12_0.c:924` compares with
  the card's DMA bits.

On the build VM (hrev60072+2416), after this: 1,082 of 1,082 objects compile, and the whole
add-on links as jam links a driver, against `kernel.so` with `--no-undefined`
(`tools/renkuos-build.sh`, step 6): 14,419,264 bytes, 11 modules in the table. Not run:
anything on hardware.

## 4. The driver on RenkuOS

### 4.1 Loading, and doing nothing until asked

- **It is a legacy driver,** installed as a non-packaged add-on (AGENTS.md §6). devfs loads
  a legacy driver when its directory is scanned (`renkuos-source/src/system/kernel/device_manager/devfs.cpp:236-251`).
  A new file in a watched driver folder is loaded as well, which is why M0's node appeared
  a few seconds after install. A driver stays loaded while it publishes a node
  (`legacy_drivers.cpp:280-360`, `:1309-1329`).
- **On load it only looks for the card:** a display-class device with vendor 0x1002 and
  device 0x7590, read from the PCI module's list. It touches no register, and publishes one
  node, `/dev/gpu/amdgpu_m1/control`.
- **A test program starts amdgpu** with an ioctl on that node, giving the IP block mask
  (§6.1). The driver then:
  - reserves the PCI device for itself (`reserve_device`, R4 §1). If another driver holds
    it, it stops;
  - runs amdgpu's own PCI probe, as Linux's PCI core would call it, with the mask set first.
  The ioctl returns amdgpu's result, and amdgpu's log goes to the syslog.
- **A second ioctl stops it** through amdgpu's own remove path
  (`amdgpu_drv.c:2547`, `amdgpu_pci_remove`), as unloading the module does on Linux.
- **So a boot is never affected by an installed test driver.** If a run hangs the machine,
  the next boot loads the driver only if something scans `/dev/gpu`, and it then waits for
  an ioctl. "Disable user add-ons" stays the way back (AGENTS.md §6).
- **No other driver claims the card.** radeon_hd doesn't list 0x7590 and refuses every
  DCN-class card (`src/add-ons/kernel/drivers/graphics/radeon_hd/driver.cpp:686-731`). The
  screen is driven through the firmware's framebuffer (R8 §8).

### 4.2 Reboot

- **RenkuOS's reboot calls no driver.** It kills every team, syncs, and resets
  (`renkuos-source/src/system/kernel/shutdown.cpp:11-34`).
- **On Linux, amdgpu runs a shutdown hook at every reboot** (`amdgpu_drv.c:2577-2600`). It
  tells the SMU the driver is unloading (`PP_MP1_STATE_UNLOAD`), then suspends the device.
  The comment there says it is done for virtual machines, which may not reset the device.
- **So each M1 run stops amdgpu through its remove path before the reboot.** Whether the
  card then comes back cleanly at the next boot is checked every run: the firmware's picture
  at boot, and the next start.
- A reboot hook for drivers in RenkuOS is a possible later proposal. M1 doesn't need one.

### 4.3 Interrupts

amdgpu asks for one vector of any type (`amdgpu_irq.c:315-321`, R3 §2.4). The card lists
MSI and no MSI-X (R3 §1.1). So the layer's `pci_alloc_irq_vectors` gives one MSI vector,
through the PCI module's `configure_msi` and `enable_msi`, and
`install_io_interrupt_handler` (R4 §1, §5). How amdgpu's handler, which runs in a hard
interrupt on Linux, runs on RenkuOS is designed in §3.18.3, step 2.

### 4.4 Part 2: the layer on the test machine (designed 2026-12-07)

**Moved ahead of the rest of part 1 by the person (2026-12-07,** "yes go ahead", after the
recommendation). The layer's RenkuOS side (`layer/src/renku`) has passed the host syntax
check and the VM build, and its Linux side runs on the host against fakes of it; none of
it has run on RenkuOS. Part 2 needs the layer only, not the ported files, so it runs now;
parts 3 and 4 keep their order.

**What it tests:** that the layer's RenkuOS side does on the real kernel what the host fakes
assume: locks, waits and wake-ups across real CPUs, time, threads, timers, work queues,
RCU, memory and pages, the log, firmware through M0's module, tasks for program threads and
teams that die, and Linux code run from a real interrupt. **The GPU is not touched:** the
layer starts its PCI side (it takes the PCI module) but binds no device and installs no
interrupt handler. PCI binding and interrupts first run at stage A.

**Sources** (`renkuos-source` `c661e7e8`):
- **A legacy driver** exports `api_version`, `init_hardware`, `init_driver`,
  `uninit_driver`, `publish_devices` and `find_device`, and gives `device_hooks`
  (`headers/os/drivers/Drivers.h:44-66`). It stays loaded while it publishes a node; it is
  unloaded through `uninit_driver` when it publishes none or its binary is replaced or
  removed while no descriptor is open (`device_manager/legacy_drivers.cpp:352-355`,
  `:463-471`, `:785-789`, `:825-828`). M0's test driver is the model
  (`src/tests/add-ons/kernel/drivers/gpu/m0test.cpp`, in M0's dev tree).
- **A kernel timer's hook runs in the timer interrupt** (`kernel/timer.cpp:243-272`, from
  `arch/x86/timers/x86_apic.cpp:45`), with interrupts disabled; `cancel_timer` waits for a
  hook running on another CPU (`timer.cpp:428-437`). A one-shot timer
  (`KernelExport.h:85-100`, `:175-177`) is the test's interrupt: amdgpu's handler wakes
  threads, queues work and arms timers (§4.3), and that is what the test's hook does.
- **A program may list the kernel team's areas and threads** when it runs as root
  (`vm/vm.cpp:6199-6221`, `team.cpp:4603-4618`), which every program on RenkuOS is (S1).
  The layer names all of its areas and threads `amdgpu …` (`page.c:186`, `:490`,
  `slab.c:767`, `io.c:76`, `RENKU_IMAGE_NAME`, `bridge.h:132`). So the probe sees from
  outside whether a stop left any.
- **The TSCs are set to 0 together at boot,** at a rendezvous, "save for +/- a few cycles"
  (`arch/x86/arch_cpu.cpp:1432-1451`). How far apart they are on the test machine is
  measured here (§11).
- **CPU temperatures:** RenkuOS has `amd_thermal`, `pch_thermal` and `acpi_thermal`, each
  publishing a node under `/dev/power` (`drivers/power/amd_thermal/amd_thermal.cpp:30`,
  `:200-204`). Which one the test machine has is read there, not assumed.
- **The add-on uses private kernel headers** (`team.h`, `thread.h`, `vm/vm.h`), so it is
  built at the commit the machine runs, as M0's module was (M0 §11): `ba6f37a4`, which is
  hrev60072+1826, until 2026-12-12, and `c661e7e8`, hrev60072+2416, since.

**Threats first** (AGENTS.md §9):
- **A program can start the layer and run its tests** through the node. Every program is
  root on RenkuOS (S1); the driver is a test build, installed only for the run and removed
  after it (§4.1's rule for M1's own node).
- **The ioctls take fixed-size structures** checked as C1 says: exact length,
  `IS_USER_ADDRESS`, `user_memcpy`, `B_BAD_ADDRESS` (`docs/develop/kernel/
  system_calls.rst:160-170`). No size, count or address comes from the program: each test
  has fixed bounds, so no program can make one run longer or allocate more.
- **One owner:** the descriptor that starts the layer owns it; another's start or test is
  refused (`B_BUSY`). The owner's stop, its close, or the probe's death stops the layer, so
  nothing of it outlives the program. `uninit_driver` stops it too, with a warning.
- **The test's timer** is cancelled before stop returns (`cancel_timer` waits for a hook
  running), so no hook runs into an unloaded image.

**The design:**
1. **One start and one stop for the layer** (`layer/src/linux/start.c`, new), used by this
   test and later by M1's control node. Start runs the inits in the order `bridge.h` sets
   for each: slab, per-CPU, tasks, the teams listener, then in the caller's entry timers,
   RCU, work queues, the radix tree, devices, I2C, firmware (M0's module), PCI (the module
   only) and the module table. A failing init undoes the ones before it, last first, and
   start returns its error. Stop undoes them all, last first; the exits already log what is
   left (`slab.c:373`, `page.c:548`, `pci.c:1878`).
2. **A test driver** (`tests/renkuos/layer_test.cpp`, the RenkuOS side): publishes
   `gpu/layer_test/control`; does nothing at load; its ioctls start, stop, run one test by
   number, and fire the test timer. It owns the timer, and calls `renku_irq_enter` and
   `renku_irq_leave` around the Linux side's hook.
3. **The tests** (`tests/renkuos/layer_ktest.c`, the Linux side, run with the layer
   started, in the ioctl's thread, which entered the layer). Each fills a result: checks,
   failures, the first failure's text, and up to four measured values. Bounded: at most one
   thread per CPU, at most 16, and about half a second of work for each CPU-bound part.
   1. *Memory:* `kmalloc` from 1 byte to 4 MiB, aligned and zeroed; `vmalloc` of 16 MiB
      written and read back; `alloc_pages` of orders 0 to 4 physically contiguous;
      `GFP_DMA32` pages below 4 GiB; `vmap` of 16 pages; all freed.
   2. *Time:* `ktime_get` never goes back on one CPU or across CPUs (a value written on one
      CPU, read on another; the largest step back is measured); `msleep(20)` and
      `udelay(100)` take at least as long, the overshoot measured; `jiffies` follows
      `ktime`; `ktime_get_real` agrees with RenkuOS's real-time clock to a second.
   3. *Locks:* one thread per CPU raises shared counters under `spin_lock_irqsave`, a
      mutex, an rwsem and two ww_mutexes taken in opposite orders, and a per-CPU counter
      under `preempt_disable`; the totals are exact. Interrupts are off inside
      `spin_lock_irqsave` and back after.
   4. *Waits:* two threads pass a token 10,000 times with `wait_event` and `wake_up`, and
      with completions; `wait_event_timeout` on a condition never true returns 0 after at
      least its timeout.
   5. *Threads, timers, work, RCU:* `kthread_run` and `kthread_stop` 100 times; 1,000 work
      items on the system queue all run; an ordered queue keeps its order; a delayed work
      and a timer fire once, not before their time; a cancelled one doesn't fire;
      `call_rcu` runs after `synchronize_rcu`, and `rcu_barrier` waits for it.
   6. *The interrupt:* 1,000 times, the RenkuOS timer fires one millisecond on; its hook,
      in `renku_irq_enter`, sees `in_interrupt` and interrupts off, takes a spinlock shared
      with the waiting thread, `complete`s it, queues a work item and arms a layer timer.
      Each reaches its thread; the wake latency is measured.
   7. *Tasks:* `current` in the ioctl's thread names the probe's thread and team; an
      interruptible wait of up to 10 s returns `-ERESTARTSYS` soon after the probe signals
      that thread; a child that entered the layer and exited leaves no task behind.
   8. *The log:* lines at each level, with a number unique to the run, reach the syslog
      once each, in order (the run script reads it).
   9. *Firmware:* `request_firmware` of M0's file gives its size; M0's module logs its
      SHA-256, which the run script compares with the pinned file's; a missing file is
      `-ENOENT`; `firmware_request_nowarn` of one logs nothing.
4. **The probe** (`tests/renkuos/layer_probe.cpp`): counts the kernel team's `amdgpu …`
   areas and threads (none before), starts, runs tests 1 to 9, stops, counts again (none),
   starts again and runs test 3, and stops; then the failure paths: every length but the
   right one, NULL, kernel and unaligned pointers, an unknown op and test, a test before
   start, a second start, a stop when stopped, another descriptor's start and test while
   started; and a child that starts the layer and is killed, after which the layer is
   stopped and nothing is left. It prints each result.
5. **The run script** (`tools/run-layer-test.sh`, host names from `tools/local.conf`):
   check the machine (`uname`), the rollback state, and that every kernel symbol the add-on
   needs is one the machine's kernel exports; install the driver, M0's `gpu` module and
   M0's firmware file non-packaged, as M0 did; three runs, 30 s apart, with the
   temperatures before and after each where a `/dev/power` node gives them; the syslog;
   cleanup, which unloads the driver.
6. **Host test first:** `tests/host/test_layer.c` starts and stops the layer twice, and
   fails each allocation of start in turn, each time undone with nothing left.

**Load on the machine:** the CPU at full load on every core for about half a second at a
time, a few seconds in all per run; at most about 20 MiB of memory; the GPU untouched; no
disk writes but the probe's output and the syslog. A run is under a minute; three runs with
pauses, about five minutes. **No reboot is planned.** One is needed only if a test hangs
the machine or enters the kernel debugger. Then a reset, and the driver doesn't load at the
next boot unless something opens `/dev/gpu`.

**Not tested here:** PCI binding, MSI and interrupt handlers on a real vector (stage A),
memory pressure and allocation failure on RenkuOS (the host covers the layer's side),
suspend, and a team dying while a thread of it is inside the layer (only a child that has
left it). *As built, the last one is tested:* see below.

**As built (2026-12-07).** Host checks first; the machine run is at the end of this
list.
- **`start.c` as designed, with one change:** the radix tree's init comes right after
  entering, before the timers, so that stop's exits run in plain reverse of start's inits.
  `renku_layer_started()` tells the driver's `uninit_driver` whether a stop is owed.
- **Start creates no areas.** The slab and page code create theirs at first use, so
  `test_layer`'s loop over area failures has nothing to fail (n = 0 is accepted). Its loop
  over heap failures failed each of more than 50 allocations of start in turn; each was
  undone with nothing left.
- **Stop can fail:** it enters the layer, which may allocate the caller's task
  (`-ENOMEM`). The driver then keeps the layer started and logs "stop failed";
  `uninit_driver` tries again.
- **`renku_task_programs()`** (`task.c`, new) counts the program teams the layer keeps a
  task for. The driver's fourth op (`LAYER_TEST_TASKS`) returns it, any descriptor may call
  it while the layer is started, and the probe uses it for the child that enters and exits
  (test 7's third point moved to the probe).
- **Timer and sleep checks are in jiffies,** not nanoseconds: Linux runs a timer once
  `jiffies` reaches its expiry (`kernel/time/timer.c:2354-2355`), and `msleep` is
  `schedule_timeout_uninterruptible(msecs_to_jiffies(...))`
  (`kernel/time/sleep_timeout.c:313-319`). The host run saw a 50 ms delayed work run at
  49.7 ms, which is correct in jiffies. The overshoot in time is still measured.
- **`kthread_stop` before the thread first runs gives `-EINTR`** (`kernel/kthread.c:431-437`),
  so test 5 waits for each thread to run before stopping it.
- **The host harness reuses joined thread slots** once all 48 are used. Reuse waits until
  then, so `test_kthread`'s check that a thread is joined at the next create still holds.
- **The probe** also tests a child killed while its thread waits inside the layer (test 7's
  interruptible wait), which the design left untested. It must die within 2 s, and the
  layer must stop with nothing left. The probe runs as root and checks that the kernel
  team's lists were not refused: for anyone else `_user_get_next_area_info` refuses another
  team's areas (`vm/vm.cpp:6214-6218`), and an empty list would pass for a clean one. Of
  the pointer checks, the probe keeps NULL, a kernel address and an unaligned buffer. The
  module's range checks (`gpu.cpp`'s `check_user_range`) are M0's, and M0's probe tested
  them.
- **The build:** `tools/renkuos-build.sh` step 5 links `layer_test` from the layer's
  objects, the Linux lib files, the module table, `layer_ktest.o` and `layer_test.o`, as
  step 3 links the layer. It builds `layer_probe` with the system's `g++`.
  `tools/vm-build.sh` copies both back. The run script is in the dev tree, next to the
  binaries. Its machine settings (`RENKU_TEST_HOST`, `LAYER_TEST_FIRMWARE`,
  `LAYER_TEST_GPU_MODULE`) are in `tools/local.conf`.
- **The VM build** (§7, 2026-12-07, hrev60072+1826): every step ok, no warning;
  `layer_test` 389,704 bytes, no undefined symbol; `layer_probe` 16,976 bytes. Dev tree
  `64bdd23`.
- **Host results:** `test_layer` 796 checks, 0 failed (run twice); `test_ktest` (tests 1 to
  6 and 8, with a harness thread as the timer interrupt) 1,400 checks, 0 failed (three
  runs); after the changes, `test_task` 170, `test_kthread` 98, `test_rcu` 3,143,
  `test_workqueue` 125 and `test_timer` 276 checks, 0 failed. The host run caught three
  mistakes in the tests themselves before any reached the machine: `-EINTR`, a last timer
  still pending, and the jiffies rounding.
- **Planted bug:** `start: workqueue left on a failed start` (`mutations.tsv`) is caught by
  `test_layer` (the test hangs at the next start, and `mutate.py` counts the hang as
  caught).

**Run on the test machine (2026-12-07):** an RX 9060 XT (1002:7590) machine, RenkuOS
hrev60072+1826, booted by the person, who was at its screen. Run over ssh with
`tools/run-layer-test.sh` (dev tree `153fb96`), as root. Raw outputs are kept locally
(`captures/`, not tracked).
- **Check:** RenkuOS running, rollback state `state_2026-12-04_06:16:52`, none of the
  test's files present; the machine's kernel defines all 80 symbols `layer_test` takes and
  all 33 M0's `gpu` module takes, compared with their version.
- **Install:** the checksums on the machine matched the built files. Listing `/dev/gpu`
  loaded the driver ("layer_test: loaded") and published `gpu/layer_test/control`.
- **First run (run 0):** all nine kernel checks passed. The program failed 1 of 55 checks:
  it expected `B_DEV_INVALID_IOCTL` for an unknown op, but RenkuOS's `common_ioctl` turns
  that into `ENOTTY` before a program sees it (`src/system/kernel/fs/fd.cpp:563-564`).
  M0's probe already expected that (`m0probe.cpp:201-204`). The program was wrong and the
  driver right: the program was fixed and rebuilt (the program only, on the VM), and the
  driver stayed loaded.
- **Runs 1 to 3, 30 s apart:** each 55 checks in the program, 0 failed, exit 0. Every
  kernel check passed in every run:
  - memory 68 checks;
  - time 31;
  - locks 32 (twice: in the first cycle and in the second);
  - waits 7;
  - threads, timers, work and RCU 214;
  - interrupt 1,004;
  - tasks 5;
  - log 1;
  - firmware 4.

  Measured, run 1 / 2 / 3:
  - the clock across CPUs went back 0 ns, in 18.1 / 19.6 / 17.2 million samples;
  - `msleep(20)` overshot by 4 / 3 / 3 µs, and `udelay(100)` by 88 / 79 / 109 ns;
  - a 50 ms delayed work ran at 49.5 / 49.1 / 49.1 ms, and a 20 ms timer at 19.5 / 19.1 /
    19.1 ms: on time in jiffies, as on the host;
  - from the timer interrupt, a wake took 3 / 4 / 4 µs on average and 15 / 14 / 18 µs at
    worst; all 1,000 work items and 1,000 timers were reached each time;
  - the locks test's threads ran on 9 to 12 different CPUs;
  - `current->pid` and `tgid` matched the program's thread and team, and the
    interruptible wait returned `-ERESTARTSYS` 300 ms in, when the program signalled.

  Each cycle and each failure path left none of the layer's areas or threads in the
  kernel team. The child that entered the layer and exited took its task with it (1
  program before, 1 after). An owner killed while idle took 3 ms or less to go, and one
  killed while waiting inside the layer took under 1 ms. Each time the layer stopped
  ("owner gone; stopping the layer") with nothing left, and started again.
- **Temperature** (`/dev/power/amd_thermal/0`, the CPU): 39.3 to 45.1, 39.3 to 44.2 and
  39.7 to 45.6 °C, before and after each run.
- **Syslog:** each run's three log lines appear once, in order, with their level words
  ("amdgpu: error: ", "amdgpu: warning: ", none for info). The firmware loaded once per
  run with the pinned SHA-256, the missing file was logged once per run, and the quiet one
  never. There was no panic, WARN, "still allocated", "left at exit", "still inside" or
  "stop failed" line.
- **Cleanup:** the files were removed, and the driver was unloaded ("driver "layer_test"
  removed", "layer_test: unloaded"); the rollback state is unchanged. An empty
  `/dev/gpu/layer_test` directory stays in devfs until the next boot. That is RenkuOS's
  behaviour at this build: unpublishing removes only the node, never the directories made
  on the way to it (`src/system/kernel/device_manager/devfs.cpp:594-602`), and a later
  node at that path replaces the empty directory (`:744`).
**Rerun at hrev60072+2416 (2026-12-12),** after the machine was updated (M0 §11), with the
layer at dev tree `9d6fd16` (then `ec1cd3a`, then `67b321c`) built against `c661e7e8` with
GCC 13.3, M0's module rebuilt there (branch `m0-shared-core-2416`). The person rebooted it, choosing RenkuOS in the other
OS's boot menu, and was at its screen. Run over ssh with `tools/run-layer-test.sh`:
- **Check:** hrev60072+2416, rollback state `state_2026-12-04_11:32:47` (+1826), the nine
  graphics packages present, nothing of the test installed; every symbol the two add-ons
  take from the kernel (80 and 33) defined in the machine's kernel.
- **Runs 1 to 3, 20 s apart, three times** (the second and third after the fixes below):
  each 55 checks in the program, 0 failed, exit 0; every kernel test "No error". Each stop,
  each failure path and each killed owner left none of the layer's areas or threads. The firmware loaded
  once per run with the pinned SHA-256; each run's three log lines appeared once, in order.
- **Temperature** (`/dev/power/amd_thermal/0`, the CPU), before and after each run: 46.7 to
  50.8, 49.5 to 53.8, 51.7 to 54.3 °C; then 50.3 to 54.1, 51.3 to 54.8, 51.2 to 54.7 °C;
  then 50.8 to 54.8, 50.8 to 54.6, 51.7 to 55.1 °C.
  ActivityMonitor shows the same sensor as its "Temperature" graph, under a graph's
  right-click menu, "Additional items" (`src/apps/activitymonitor/ActivityView.cpp:991-1013`,
  `DataSource.cpp:34`, `:236-240`).
- **Found: a false "still running at exit" warning** for an "amdgpu kworker/u0:N", at the
  layer's stop, in 2 of the first 3 runs and 1 of the second 3; none at +1826. The join
  after it waited, and nothing was left. The cause is the layer's workqueue exit:
  `renku_workqueue_exit` tells the idle workers to die and wakes them, but waits only for
  the pools' counts, which `set_worker_dying` lowers at once (`workqueue.c`, the layer's), so
  the final kthread join can find a worker that has not yet returned. Linux waits for each
  dying worker with `kthread_stop_put` in `reap_dying_workers`
  (`linux-7.3/kernel/workqueue.c:2962-2971`). A first fix, made before the cause was
  found, stays: `kthread.c` now warns only for a thread whose function has not returned
  (a `returned` flag set before `exited` is completed), as a stopped thread can still be
  leaving when `kthread_stop` returns. It was not the cause here.
- **Fixed (dev tree `67b321c`):** the layer reaps dying workers as Linux does. A dying
  worker returns from `worker_thread` without freeing itself (`:3516-3526`), and
  `reap_dying_workers`, taken unchanged, stops each one with `kthread_stop_put` and frees
  it. This runs from `idle_cull_fn` (`:3097`) and from `renku_workqueue_exit`.
  `kthread_stop_put` is Linux's (`kernel/kthread.c:769-785`). `idle_cull_fn` doesn't take
  `wq_pool_attach_mutex` and doesn't call `detach_dying_workers` (`:3069-3075`,
  `:3094-3095`): they guard CPU unbinding and the list of attached workers (`:2821-2827`),
  and the layer's unbound pools have neither. The host test of workqueues now checks that
  no "still running at exit" warning comes at the join: all 29 host tests passed, then
  `test_workqueue` 10 more times, 126/126 each. In the third set of runs on the machine
  there was no such warning, and no other warning.
- **Cleanup:** the files removed, `drivers/bin` kept empty; the rollback state unchanged.

- **Not tested on the machine:** PCI binding and interrupts on a real vector (stage A);
  memory pressure; "Disable user add-ons" (not needed: nothing went wrong); a second boot;
  the NVIDIA machine.

### 4.5 Plan phase 2: amdgpu starts at load (designed 2026-12-13)

This replaces §4.1's "doing nothing until asked" for the driver that ships; §4.1's control
node with stage masks stays the way to diagnose a failed run. The person's direction
(2026-12-12): build the whole path, then one machine session.

**How RenkuOS loads it** (`renkuos-source`, `src/system/kernel/device_manager/`):
- A legacy driver in `drivers/dev/graphics` is loaded when that directory is scanned, which
  app_server's open of `/dev/graphics` does (`devfs.cpp:236-251`): `init_hardware`, then
  `init_driver`, then `publish_devices` (`legacy_drivers.cpp:416-444`).
- **All three run under devfs's driver lock** (`sLock`, taken at `:599`). Every other
  legacy driver load or first open waits while amdgpu starts: seconds, firmware included.
  amdgpu's start touches no `/dev` node (firmware comes from the file system through the gpu
  module), so it can't deadlock on that lock. Accepted: Linux starts amdgpu synchronously at
  probe as well.
- **A driver that publishes nothing is unloaded at once** (`:345-350`), which would run
  `uninit_driver` and stop amdgpu. So the driver always publishes its control node.
- It stays loaded while it publishes (`:280-360`). It is unloaded only when its binary
  changes and no node is open (`reload_driver`, `:684-760`): `uninit_driver` then stops
  amdgpu through its remove path.

**What the driver does:**
1. `init_hardware`: finds the card in the PCI module's list, vendor 0x1002 and display
   class, without touching it. None: `B_ERROR`, and devfs unloads the driver.
2. `init_driver`: reads the driver settings file `amdgpu` (`load_driver_settings`, as vesa
   does, `vesa.cpp:448-452`). With `start false` it starts nothing: the escape hatch beside
   "Disable user add-ons". Otherwise it starts the layer with the card (`renku_layer_start`)
   and binds it (`renku_pci_bind`), which runs amdgpu's probe. If either fails, the layer
   is stopped, the error is logged, and `init_driver` fails: devfs unloads the driver and
   app_server falls back to `framebuffer`.
3. `publish_devices`: `gpu/amdgpu/control` (below); phase 3 adds the display node.
4. `uninit_driver`: unbinds the card (amdgpu's remove) and stops the layer.

**One card.** The layer drives one (`pci.c`, `sCard`). With several AMD display devices it
takes the one holding the boot framebuffer (`renku_vga_card_added`'s rule), else the first
in the PCI module's list. Driving more is later work.

**Video blocks off, by type** (patch 0002). §6.1's mask is by position, which differs per
card. For every card, `amdgpu_device_ip_early_init`'s mask test (`amdgpu_device.c:2100-2103`)
also disables UVD, VCE, VCN and JPEG blocks, logged as Linux logs a masked block. Video is
outside M1 and M2 (§1). Disabling a block is what Linux's own `ip_block_mask` does.

**The control node, read only.** One ioctl, status: started, bound, the card's PCI
location and IDs, and the last error. Exact size, copied out with the gpu module's
`copy_out`. No program can start, stop or configure amdgpu through it; the stage masks stay
a test build's (§6.1). **Threats** (R9): a program learns what `listdev` shows already.

**Reboot.** RenkuOS calls no driver at reboot (§4.2), so amdgpu's shutdown hook (SMU
unload) doesn't run. Linux's comment says the hook is for virtual machines, which may not
reset the device (`amdgpu_drv.c:2587-2591`). That a PC's reboot resets the card without it
is *not verified*, from a source or on this card: phase 5 checks a clean reboot and the
next start, and a reboot hook for drivers stays the possible RenkuOS proposal of §4.2.

**What phase 2 alone would do on the screen:** amdgpu's display init reprograms the display
engine, so the firmware's picture can go away, and app_server's `framebuffer` would draw
into memory nothing shows. So phase 2 is never installed without phase 3 (the person's
direction, 2026-12-12).

## 5. Firmware

- **Only from `linux-firmware-20261124`.** The 12 files loaded by default for this card are
  in R3 §2.3: 3,158,960 bytes. The test install copies them into the non-packaged firmware
  folder, after checking each one's SHA-256 against the pinned clone. Each load is logged
  with its path, size and SHA-256 (M0 §3.6).
- **They are newer than what the other OS loads** on this machine: ME, PFP, MEC, VCN and the
  display firmware differ (R3 §1.4). The pinned set is the one tested. If a block fails, the
  firmware is one thing to compare.
- **amdgpu parses each file as untrusted data,** in its own unchanged code (M0 §3.5).
- **The PSP loads every other block's firmware into the card,** and the SMU's first: on PSP
  14.0.2 `autoload_supported` stays true (`amdgpu_psp.c:184`, `:268-272`) and
  `pmfw_centralized_cstate_management` is false (`:117-134`), so `psp_load_non_psp_fw`
  loads the SMU's firmware before the rest (`:3515-3526`).

## 6. Bring-up on the card

### 6.1 Stages

amdgpu's `ip_block_mask` turns off blocks by their position in the order they were added
(`amdgpu_drv.c:167`, `:406-413`; `amdgpu_device.c:2096-2104`). On this card, from the order
Linux used (R3 §1.4):

| Bit | Block |
|---|---|
| 0 | soc24 common |
| 1 | GMC 12 |
| 2 | IH 7 |
| 3 | PSP 14 |
| 4 | SMU 14 |
| 5 | display |
| 6 | GFX 12 |
| 7 | SDMA 7 |
| 8 | VCN 5 |
| 9 | JPEG 5 |
| 10 | MES 12 |

The stages, a choice of this design:

| Stage | Mask | Adds | Firmware loaded |
|---|---|---|---|
| A | `0x007` | common, memory controller, interrupts | none |
| B | `0x00f` | PSP | SOS, TA |
| C | `0x01f` | SMU | SMU |
| D | `0x03f` | display | display (DMCUB) |
| E | `0x4ff` | GFX, SDMA, MES: the gate | the rest of R3 §2.3's list but VCN |

- Each stage is one run, and a reboot. Stage E is the gate, and runs three times.
- **Whether amdgpu starts cleanly with blocks masked is not verified,** on Linux either. The
  parameter is marked unsafe (`module_param_named_unsafe`, `amdgpu_drv.c:413`). If a stage
  fails, the code is read to tell masking from a layer fault before anything is changed.
  The person may choose to give a baseline: the same mask on Linux, added at the boot menu
  of the other OS for one boot. That needs root there, which is theirs.
- Disabled blocks log "disabled ip block: <n> <name>" (`amdgpu_device.c:2101-2102`). So each
  run shows that the bits match the blocks.

### 6.2 Keeping the hardware safe

- **amdgpu's defaults, unchanged.** Overclocking is off: the default `ppfeaturemask`,
  `0xfff7bfff` (`amdgpu_drv.c:202`), lacks `PP_OVERDRIVE_MASK`, `0x4000`
  (`amd/include/amd_shared.h:230`). The test sets no other parameter but `ip_block_mask`.
  It never touches clocks, voltages, power limits or fan control.
- **The start-up is the one Linux runs on this card at every boot** of the other OS (R3
  §1.4), with the same code. The difference is the layer underneath, which is why each stage
  runs alone first.
- **Load:** amdgpu's start-up runs its own ring and buffer tests, which are a few commands.
  On Linux the whole start took about 0.8 s (R3 §1.4). The GPU is otherwise idle. A run is
  seconds, then the remove, then a reboot.
- **Temperature:** RenkuOS can't read the GPU's temperature before the SMU runs. From stage
  C on, the test driver logs the GPU's temperature through amdgpu's own sensor read, the
  call Linux's hwmon makes. Whether that read works in the masked stages is not verified.
- **Unknown:** what controls the fans and thermal limits between the moment the driver
  loads the SMU firmware and the moment the SMU is started, and in a run that stops
  between the two. It is the same window as on Linux. The runs keep it short.

### 6.3 The screen (P5, by reading)

- **amdgpu doesn't take a discrete card's picture over seamlessly.**
  `amdgpu_device_seamless_boot_supported` is false for any card that isn't an APU
  (`amdgpu_device.c:1269-1270`). So the display block's start blanks every DisplayPort
  display (`display/dc/hwss/dcn401/dcn401_hwseq.c:235`) and powers the pipes down
  (`:243-250`).
- **Expected from stage D on:** the screen goes black when the display block starts, and
  stays black until the reboot. Before stage D the picture is expected to stay. What GMC's
  start does to the firmware's framebuffer is not known. P5 watches both, with the person
  at the machine.
- On Linux the console moves to amdgpu's framebuffer (R3 §1.4). The layer has no fbdev, so
  that doesn't happen on RenkuOS. M2 brings the picture back through the display path.
- **The firmware framebuffer handover** (`aperture_remove_conflicting_pci_devices`):
  designed in §3.18.4, step 2. *Corrected 2026-12-12:* this said app_server's writes into
  the firmware's framebuffer harm nothing. On this card amdgpu reserves none of that VRAM,
  so its GART table and page tables could lie there from stage A, and writes there would
  steer the GPU's DMA. Step 2 keeps that VRAM reserved (patch 0001), as radeon_hd does.

## 7. Building

- **On the VM, with GCC 13.3,** as M0 (M0 §11).
- **First build on RenkuOS (2026-12-06),** on the build VM (nightly hrev60072+1826), with
  GCC 13.3 against `renkuos-source` `ba6f37a4` (`tools/renkuos-build.sh`, run through
  `tools/vm-build.sh`). Run once:
  - the layer's Linux side (`layer/src/linux`) and the seven Linux `lib/` files it relies
    on compiled;
  - its RenkuOS side (`layer/src/renku`, 8 files) compiled with jam's own flags for a
    kernel driver, read with `jam -n -a -dx radeon_hd`, `-Werror` included;
  - linked as a kernel add-on as jam links a driver (`-shared -nostdlib --no-undefined`
    against `kernel.so` and `libgcc-kernel.a`): 155,272 bytes, no undefined symbol. So
    every kernel function the layer calls is one `kernel.so` exports. The link has no
    driver hooks yet, and was not loaded;
  - a census of the ported modules: 12 of 1,060 Linux files compiled (amdgpu 4 of 949,
    drm 1 of 46, the builtin `lib/` files 7 of 11). Each other file stops at its first
    missing header: `linux/kgdb.h` for 525, through DC's `os_types.h:31`, then
    `xarray.h` 152, `firmware.h` 81, `pci.h` and `module.h` 28 each. The headers groups
    still to do (§3.12) are what is missing.
  - *Not checked:* that this `kernel.so`, built from the source at `ba6f37a4`, exports
    the same symbols as the nightly's kernel.
  - *Rerun after §3.16.3 step 2 (2026-12-06, the VM at hrev60072+1826):* every step ok;
    the link 198,120 bytes, no undefined symbol; census 14 of 1,062 (the builtin `lib/`
    files 9 of 13, with `rbtree.c` and `timerqueue.c`; amdgpu 4 of 949, drm 1 of 46).
    First missing headers: `kgdb.h` 540, `xarray.h` 151, `firmware.h` 82, `module.h` 29,
    `pci.h` 28.
  - *Rerun after §3.16.5 (2026-12-07, the VM at hrev60072+1826):* every step ok, the
    RenkuOS side's eight files included; the link 209,912 bytes, no undefined symbol;
    census 15 of 1,063 (the builtin `lib/` files 10 of 14, with `ratelimit.c`; amdgpu 4 of
    949, drm 1 of 46). First missing headers: `kgdb.h` 537, `xarray.h` 148, `firmware.h`
    83, `module.h` 29, `pci.h` 27, `seq_file.h` 22, `dev_printk.h` 19. `seqlock.h` is no
    longer among them.
  - *Rerun after `kgdb.h` and §3.17 (2026-12-07, the VM at hrev60072+1826):* every step
    ok; the link 260,344 bytes, no undefined symbol. The per-CPU section is in it,
    `renku_percpu`, 16 bytes (the radix tree's preloads), between `.data` and `.bss` in
    the writable segment, with `__start_renku_percpu` and `__stop_renku_percpu` defined
    (protected, so no dynamic relocation names them); *not yet seen loaded.* Census 25 of
    1,063: amdgpu 11 of 949 (4 before `kgdb.h`), the builtin `lib/` files 13 of 17 (with
    `xarray.c`, `idr.c`, `radix-tree.c`), drm 1 of 46. First missing headers: `i2c.h`
    536 (the display files, after `kgdb.h`), `asm/ioctl.h` 168 (most of the files that
    stopped at `xarray.h`), `firmware.h` 82, `module.h` 29, `pci.h` 28, `seq_file.h` 22,
    `dev_printk.h` 20. Between VM builds, `tools/host-census.sh` runs the same census with
    the host's GCC in seconds; its counts differ a little (554 for `i2c.h`), so the VM's
    are the ones recorded.
  - *Rerun after §3.18's part 1 (2026-12-07, the VM at hrev60072+1826):* every step ok,
    with no warning in steps 1 to 3; the module table built (0 modules: the test link
    holds the layer alone), and the link 306,040 bytes, no undefined symbol. Census 28 of
    1,067 (1,066 before, with `lib/kasprintf.o` added): amdgpu 11 of 949, the builtin
    files 14 of 18, drm 1 of 46, `drm_display_helper` 1 of 9, `drm_kms_helper` 1 of 17.
    First missing headers: `i2c.h` 548 (part 2), `dma-fence.h` 202, `pci.h` 67 (part 3),
    `seq_file.h` 29, `stackdepot.h` 26, `mempool.h` 21, `irqreturn.h` 21. `firmware.h`,
    `module.h` and `dev_printk.h` no longer appear. The host census agrees (557 for
    `i2c.h`, 204 for `dma-fence.h`).
  - *Rerun after §3.18's part 2 (2026-12-07, the VM at hrev60072+1826):* every step ok,
    with no warning in steps 1 to 3 (the layer's new `i2c.c` and `main.c` among them);
    the module table 0 modules, and the link 314,320 bytes, no undefined symbol. Census
    29 of 1,067: `i2c_algo_bit` 1 of 1, the rest as before. `i2c.h` no longer appears;
    the files it stopped now stop at `hdmi.h` (541), then `dma-fence.h` 202, `pci.h` 66
    (part 3), `seq_file.h` 29, `stackdepot.h` 27, `irqreturn.h` 21, `mempool.h` 20. The
    host census was not rerun.
  - *Rerun after §3.18's part 3, step 1 (2026-12-07, the VM at hrev60072+1826):* every
    step ok, and the copied-back logs of steps 1 to 3 hold no warning (the layer's new
    `pci.c` and `io.c`, and `pci.cpp`); the module table 0 modules, and the link 342,952
    bytes, no undefined symbol. Census 29 of 1,067, as before. `pci.h` and `irqreturn.h`
    no longer appear; the files they stopped now stop further on: `hdmi.h` 550,
    `dma-fence.h` 253, `stackdepot.h` 48, `seq_file.h` 39, `mempool.h` 21,
    `dynamic_debug.h` 14, `debugfs.h` 14, `uaccess.h` 9. The host census was not rerun.
  - *Rerun after §3.18's part 3, step 2 (2026-12-07, the VM at hrev60072+1826):* every
    step ok, and the copied-back logs of steps 1 to 3 hold no warning (the layer's new
    `irq.c`, and `pci.c`'s vectors and `pci.cpp`'s MSI and handler calls); the module
    table 0 modules, and the link 354,368 bytes, no undefined symbol. Census 29 of 1,067,
    as before; the first missing headers now count `hdmi.h` 547, `dma-fence.h` 251,
    `stackdepot.h` 49, `seq_file.h` 39, `mempool.h` 21, `dynamic_debug.h` 14, `debugfs.h`
    14, `uaccess.h` 9. The host census was not rerun.
  - *Rerun after §3.18's part 3, step 3 (2026-12-07, the VM at hrev60072+1826):* every
    step ok, and no step's log holds a warning; the layer's new `dma.c` and `vmrange.c`
    compiled in step 1; the module table 0 modules, and the layer's link 372,448 bytes, no
    undefined symbol; `layer_test` 400,240 bytes. Census 29 of 1,067, as before; the first
    missing headers count `hdmi.h` 548, `dma-fence.h` 251, `stackdepot.h` 48, `seq_file.h`
    39. The host census was not rerun.
  - *Rerun after §3.18's part 3, step 4 (2026-12-08, the VM at hrev60072+1826):* every
    step ok; the logs of steps 1, 2, 3 and 5 hold no warning (the layer's new
    `pci_state.c`, `pci_rom.c` and `pci_internal.h`, and `pci.cpp`'s bus numbers); the
    module table 0 modules, and the layer's link 402,416 bytes, no undefined symbol;
    `layer_test` 432,512 bytes. Census 29 of 1,067, as before; the first missing headers
    count `hdmi.h` 560, `dma-fence.h` 254, `stackdepot.h` 48, `seq_file.h` 39. The census
    log holds five warnings, all in `drm_file.h` (`struct inode`, `poll_table_struct` and
    `seq_file` declared in parameter lists) from `drm_trace_points.c`, which then stops at
    `tracepoint.h`; whether earlier census logs held them is not known (they were
    overwritten). The host census was not rerun.
  - *Rerun after §3.18's part 4, step 1 (2026-12-08, the VM at hrev60072+1826):* every
    step ok; the logs of steps 1, 2, 3 and 5 hold no warning (the layer's new `acpi.c`,
    `asm/acenv.h` and `renku/acpi.cpp`); the module table 0 modules, and the layer's link
    425,472 bytes, no undefined symbol; `layer_test` 455,408 bytes, `layer_probe` 16,976.
    Census 29 of 1,067, as before; the first missing headers count `hdmi.h` 537,
    `dma-fence.h` 248, `stackdepot.h` 48, `seq_file.h` 38. The census log holds the same
    five `drm_file.h` warnings as after part 3. The host census was not rerun.
  - *Rerun with §4.4's layer test (2026-12-07, the VM at hrev60072+1826):* every step ok,
    and no step's log holds a warning; the module table 0 modules, and the layer's link
    357,784 bytes (with `start.c`), no undefined symbol. New step 5: the test driver
    `layer_test` links with `--no-undefined`, 389,704 bytes, and exports the six legacy
    driver symbols; `layer_probe` builds with the VM's `g++ -Wall -Werror`, 16,976 bytes.
    Census 29 of 1,067, as before; the first missing headers count `hdmi.h` 551,
    `dma-fence.h` 253, `stackdepot.h` 49, `seq_file.h` 39. The host census was not rerun.
- **RenkuOS's flags for a kernel add-on,** read from jam's own command for M0's module on
  the VM (`jam -n -dx gpu`, 2026-12-04; recorded locally):
  - compiled with `-ffreestanding -nostdinc -fno-strict-aliasing
    -fno-delete-null-pointer-checks -fno-tree-vectorize -mno-red-zone
    -fno-omit-frame-pointer -D_KERNEL_MODE`, and RenkuOS's header paths;
  - linked `-shared -nostdlib --no-undefined` against `kernel.so` and
    `libgcc-kernel.a`, with `crtbeginS.o`, `crtendS.o` and `haiku_version_glue.o`.

  So every symbol must come from the add-on itself or from the kernel. `generic/gpu` is
  reached with `get_module`, not linked.
  - *Corrected:* the first version of this note gave `-fno-pic -mcmodel=kernel`
    (`ArchitectureRules:449`). Those are the flags for the kernel itself, not for add-ons.
- **Linux 7.3's flags, file by file,** from P1's build (each object's `.o.cmd`). They are
  sorted into three groups:
  - **Kept, because they change what the code means:** `-std=gnu11`, `-fno-strict-overflow`,
    `-funsigned-char`, `-fshort-wchar`, `-fno-common`, `-fms-extensions`,
    `-fstrict-flex-arrays=3`, `-fno-builtin-wcslen`. Also kept: `-ftrivial-auto-var-init=zero`,
    which zeroes uninitialised stack variables, a hardening the code is written with.
    Each file's own `-D` and `-I` flags are kept too.
  - **Kept as errors:** the warnings Linux makes errors for every file (§3.8). *Corrected:*
    the first version of this sort left them out.
  - **Turned off, as Linux's GCC build does:** `-Wno-maybe-uninitialized`
    (`scripts/Makefile.warn:168-170`). *Corrected (2026-12-06):* the first version missed
    it (§3.14, *As built*).
- **No symbol exports.** The port is one add-on, so nothing is exported to another module.
  The build defines `__DISABLE_EXPORTS`, Linux's own switch that makes `EXPORT_SYMBOL`
  nothing, as for its UEFI stub (`include/linux/export.h:41-48`).
- **Linux's section markers stay.** `__init` and its relatives put code and data in sections
  of their own, such as `.init.text` (`include/linux/init.h:45-50`). Linux frees them after
  start-up. RenkuOS loads an add-on by its segments. Where those sections land, and that
  nothing frees them, is *to check at link*.
  - **Floating point exactly as Linux:** 93 of the 1,076 objects under `drivers/gpu/drm`
    are built with `CC_FLAGS_FPU`, `-msse -msse2 -mhard-float`
    (`linux-7.3/arch/x86/Makefile:87-89`). Every other object gets `-mgeneral-regs-only`.
  - **Dropped, as Linux's own machinery:** `-mcmodel=kernel` and `-fno-PIE` (RenkuOS's
    model applies), the retpoline and return thunks, `-fpatchable-function-entry` (ftrace),
    `-fcf-protection=branch`, and the stack protector guard in `%gs`. These are
    build artefacts in P1's count too (R3 §8.3).
    - Dropping the thunks means this code has the same Spectre v2 exposure as the rest of
      RenkuOS's kernel. RenkuOS's add-on flags have none.
    - Dropping `-fstack-protector-strong` with it: whether RenkuOS's kernel offers a stack
      protector to add-ons is not read yet.
- **Size:** P1's amdgpu with its display code had 11.7 MB of code (R3 §8.2), plus about
  1 MB for DRM and the rest. RenkuOS reserves the add-on's whole size in kernel address
  space (`src/system/kernel/elf.cpp:2418-2423`), and refuses an image whose memory size
  exceeds its file size by more than 8 KiB (`:2411-2416`). The build checks both.
- **The layer's RenkuOS side is C++.** RenkuOS's private kernel headers are: `smp.h`
  declares `CPUSet` as the C++ template `FixedSizeBitmap` outside any `__cplusplus` guard
  (`headers/private/kernel/smp.h:43`; a class of its own before hrev60072+2416). So a RenkuOS-side file that includes them is
  `.cpp`, with the bridge header inside `extern "C"`. *Found 2026-12-05:* `lock.c` was C,
  and could not have compiled; it is `lock.cpp` now (dev tree `93587d7`). The dev tree's
  `tools/renkuos-syntax-check.sh` runs the host's `g++ -fsyntax-only` on those files
  against a RenkuOS source tree's headers, with a declarations-only `<new>`. It catches
  such mistakes before a RenkuOS build, and is not one.
- **Where the source lives:** a dev tree of its own (§10). The parts are the pinned Linux
  files, the patch series, the layer, the RenkuOS driver, and a build file.

## 8. Threats and answers

| Threat | Answer |
|---|---|
| A program reaches amdgpu through M1's driver | M1 publishes no DRM node. The control node exists only while the test driver is installed for a run. Every program is uid 0 on RenkuOS (S1), so while it is installed any program can start or stop amdgpu. That is accepted for a test build, and never shipped |
| The layer turns a failing check into success | §3.2's rules; each stub that succeeds is listed |
| The GPU writes outside the memory given to it (no IOMMU, S4) | DMA addresses come only from the layer's `dma_map_*` and page allocations, checked against the DMA mask. amdgpu's GPU page tables are its own code, unchanged |
| Firmware that isn't AMD's | only the pinned files, checked by SHA-256 at install, and logged with SHA-256 at each load (§5) |
| A hang leaves the machine unbootable | the driver does nothing at boot (§4.1); "Disable user add-ons" |
| Overheating | §6.2 |

R9's checklist items M1 touches: C12 (firmware), and the shim rule. The items about ioctls
and handles start at M2 and M3.

## 9. Tests

*To write per part.* The gate and the stages are in §6.1. Each run records:

- the RenkuOS build (`uname -a`), the card from `listdev`, the mask;
- amdgpu's log from the syslog: each block's start and firmware version, and every warning;
- the temperature reads (§6.2);
- what the person saw on the screen;
- that the remove ran, and what the next boot showed.

**Host tests of the layer's Linux side** (dev tree `tests/host/`, `make run`) check its
logic on a host's threads. A harness stands in for the RenkuOS side with pthreads, under
the same contract. So they say nothing about the layer on RenkuOS; part 2 tests that.

- **`ww_mutex`** (§3.7). The scenarios are those of Linux's
  `kernel/locking/test-ww_mutex.c:124-580`, written here:
  - one context locking a lock twice;
  - ABBA with and without backing off;
  - cycles of 2 to 8 threads;
  - stress in order, reordered, and on one lock, 6 threads on 16 locks, each lock
    checked for two holders at once.

  Then the rules §3.7 names, each for both classes:
  - who dies in wait-die;
  - wound-wait's wound, seen at the next contended lock and not at an uncontended one,
    and waking a wounded holder asleep on another lock;
  - a holder without a context makes nobody die;
  - trylock records the context;
  - `-EINTR` from an interruptible wait only.

  **Result, 2026-12-05, on the desktop host (x86_64 Linux, GCC 14):** 4 runs of about
  45 million checks each, 0 failures. Three deliberately broken variants were each caught:
  - no death on a wound: wound-wait ABBA hangs, ended by the test's time limit;
  - trylock not recording the context: the two-lock test fails;
  - dying with no locks held: the stress test fails.

  Run again on 2026-12-05 with the atomics of §3.8 under it (the stamp is Linux's
  `atomic_long_inc_return_relaxed`): 45,781,898 checks, 0 failures.
- **`refcount_t` and `kref`** (§3.8, §3.9), Linux's own code built as the port builds it,
  on the layer:
  - each kind of counting error saturates the count, and the first of each kind warns
    through the layer's `WARN`, which returns. Five kinds are checked: overflow, addition
    on 0, underflow, decrement to 0, and `inc_not_zero` overflow;
  - a saturated count is never released, over 1,000 puts and gets;
  - 6 threads each take and drop a reference 100,000 times, and the object is released
    once, by the last put only;
  - `kref_put_mutex` and `kref_put_lock` call the release with the layer's lock held.

  **Result, 2026-12-05, on the desktop host:** 1 run, 1,049 checks, 0 failures; the five
  warnings were printed. A deliberately broken variant was caught: with `LOCK_PREFIX` empty,
  as without `CONFIG_SMP`, the object was released 10 times while held, and 14 checks
  failed.

- **The formatter and `printk`** (§3.10): the layer's `vsprintf.c` and `printk.c`, built as
  the port builds them, and linked into every host test, so a `WARN` in the tests above
  goes through them. The harness stands in for the RenkuOS side of the log.
  - Linux's `lib/tests/printf_kunit.c` cases for every conversion kept: basic, numbers
    (with `hh`), strings, NULL, error and invalid pointers, `%ph`, `%ptSp`, `%pe`, fourcc.
    Each at every buffer size from 0 to its length + 1, checking the return value, the
    terminator and the bytes around the buffer, as Linux's `do_test` does.
  - The port's own: a plain `%p`, `%pK` and an unknown extension print no address; `%pV`;
    `%pad`, `%pap`; `%pGg`; `%pO`; `%pE`; `%ps` inside and outside the image; `hh` and
    `t` take their argument; `%s` of error values and first-page pointers.
  - Refusals: an unknown conversion inside `printk` warns at the second level and cuts the
    message; `%n`, `%f` and `%j` stop the output; the open line is closed by the next.
  - Levels and `KERN_CONT`; levels read after formatting (from an argument; two
    headers, the first counting; `KERN_CONT` after a level); `print_hex_dump`'s lines,
    from `lib/hexdump.c`; a 2,000-character message cut to 1,023 with its newline; the
    program-thread limit (10, then 6 dropped and reported after 5 s) and none on a kernel
    thread; `WARN`'s lines; `panic` ending in `renku_panic`, in a child process.

  **Result, 2026-12-05, on the desktop host:** 1,210 checks, 0 failures; with them
  `ww_mutex` 44,269,205 and `refcount` 1,049, 0 failures. Three broken variants were each
  caught: `%p` printing the address (120 failed), a burst of 11 (2), a cut line without
  its newline (1). Not tested: a third nesting level, which needs a warning inside a
  warning's formatting.

  **Rerun, 2026-12-05,** with the levels read after formatting (§3.10) and `errname.c` and
  `hexdump.c` taken: 1,213 checks, 0 failures. A variant where the last level counts was
  caught (1).
- **`linux/kernel.h`'s bit helpers** (§3.11), `tests/host/test_bitops.c`: `hweight8` to
  `hweight64`, `ffs`, `fls`, `fls64`, `__ffs`, `__fls`, `ffz`, `ilog2`, the power-of-two
  helpers, over edge values, every single bit and random words, each against a plain loop
  written in the test. Values pass through a function the compiler can't see into, so the
  run-time code is tested, not the compile-time branches. Then a bitmap under random
  set, clear, change and test-and operations, against a plain array; and four threads
  setting and clearing their own bits of the same words.

  **Result, 2026-12-05, on the desktop host:** 8,126,122 checks, 0 failures. Caught: an
  empty `LOCK_PREFIX` (1,974 failures, the threads' bits lost), a `hweight32` cut to five
  bits (2).
- **Lists** (§3.12), `tests/host/test_list.c`: random adds, deletes and moves against a
  plain array, both directions; `list_del`'s poison and that it is non-canonical;
  `list_sort`'s order and stability; `llist_add` from four threads, nothing lost, each
  thread's order kept. **Result, 2026-12-05, on the desktop host:** 1,000,575 checks, 0
  failures. Caught: the poison without `ILLEGAL_POINTER_VALUE` (3), an unstable
  `list_sort` (50,366).
- **kmalloc, kfree and vmalloc** (§3.13), `tests/host/test_slab.c`. The harness now
  models interrupts as the RenkuOS side does: each host thread is a CPU with its own flag,
  the first spinlock taken disables interrupts and the last released restores them, and
  `local_irq_save` sets the flag. A mutex, a condition variable, the heap or an area used
  with interrupts disabled fails any test, as it panics a debug kernel. The harness's heap
  fills every block with `0xa5`, and its areas are `mmap`ed. The test covers:
  - every size from 1 byte to 64 KiB: alignment against the largest power-of-two divisor,
    zeroed, `ksize` exact; zero size; the largest size and one byte over;
  - interrupts enabled with and without waiting; interrupts disabled through
    `local_irq_save` and under spinlocks: the reserve used, a class emptied, refilled by
    the daemon and by a blocking call; blocking flags refused with a warning; `kfree`
    deferred;
  - frees refused: a stack address, inside a block, twice, the other kind;
  - `krealloc` up, down, to 0, from `NULL`, failing; `__GFP_NOFAIL` retrying; the array
    and `*_obj` forms and their overflow; `vmalloc`, `vfree` with interrupts disabled,
    area failure; `kvmalloc` on both sides of a page, above `KMALLOC_MAX_SIZE` and
    `INT_MAX`; `kvrealloc` both ways; `kmem_cache` in Linux's three forms, with
    `SLAB_HWCACHE_ALIGN`, and refused with RCU, a constructor or a bad alignment; the
    duplicators and `kfree_const`;
  - 20,000 blocks, then freed in random order, the rest looked up after every 1,000;
  - eight threads, 100,000 random operations each, a quarter under a shared spinlock,
    each block checked for its own fill before it is freed;
  - after `renku_slab_exit`, no heap block and no area left.

  **Result, 2026-12-06, on the desktop host:** 1,443,574 checks, 0 failures, in three
  runs, with the five earlier tests passing under the new harness each time. All 31
  planted bugs in `tests/host/mutations.tsv`, run by `tests/host/mutate.py`, were caught:
  a missing `memset` (heap and reserve), alignment always 8, reserve blocks not aligned,
  `kfree` never deferred, the heap used with interrupts disabled, blocking allowed there,
  no refill, the largest size unchecked, `__GFP_NOFAIL` not retrying, unknown and
  other-kind frees, three table bugs (a shift condition off by one, deletion leaving a
  hole, growth dropping entries), three `krealloc` bugs, three `kvmalloc` bugs, `vfree`
  deleting with interrupts disabled, the daemon not deleting, two leaks at exit,
  `SLAB_HWCACHE_ALIGN` ignored, RCU or constructor accepted, `kfree_const` freeing
  constants, `kstrndup` ignoring its limit. Not tested: an atomic insertion into a shard
  past seven eighths, which needs more atomic allocations at once than the reserve
  holds. `layer/src/renku/memory.cpp` passed the host syntax check only.
- **Pages and `vmap`** (§3.14), `tests/host/test_page.c`. The harness's fake RAM is a
  sparse 8 GiB `memfd`; a block's physical address is its offset there, nothing is below
  1 MiB, and a block's area and a `vmap` are both shared mappings of it. So they alias as
  on RenkuOS: a write through one is read through the other. A freed block is punched out
  of the file, so it reads as zero when given again, as RenkuOS clears a new area. The test
  covers:
  - every order from 0 to 10: kernel and physical addresses aligned to the block, zeroed,
    each page's address, frame and `virt_to_page` back, the block's bounds; order 11 and
    40 refused;
  - `GFP_DMA32` below 4 GiB while other blocks go above it; `GFP_NOWAIT` not waiting; the
    `get_free_pages` forms; `GFP_DMA`, `__GFP_COMP`, node 1 and interrupts disabled
    refused; RenkuOS failing, logged or quiet; `__GFP_NOFAIL` retrying;
  - frees refused: a page not first, the wrong order, a fake page, a forged page naming a
    live block (on the stack and inside the block), `NULL`, twice, a block a `vmap` maps;
    a free with interrupts disabled, finished by the daemon;
  - `vmap` of eight pages from four blocks, two of them neighbours in RAM and one page
    twice: every write through it seen at `page_address` and back; its refusals (cache
    type, flags, 0 pages, more than RAM, a foreign page, a page past a block's last,
    interrupts disabled, RenkuOS failing) and `vunmap`'s;
  - the scatter-list merge rule within and across blocks; the caching calls; the RAM
    totals;
  - eight threads, 4,000 random operations each, with `vmap`s of their own blocks, each
    block checked for its own data;
  - after `renku_pages_exit` and `renku_slab_exit`, no block, mapping, heap block or area
    left.

  **Result, 2026-12-06, on the desktop host:** 42,685 checks, 0 failures, in three runs,
  with the six earlier tests passing each time. Of 16 planted bugs, all were caught:
  `GFP_DMA32` ignored, `block_of` without its upper bound or without the table lookup, a
  free ignoring the `vmap` count, the order or the first page, `vmap` merging by base only,
  its fast path crossing a block's end, its counts not taken or not given back,
  `page_address` without the index, allocation and `vunmap` with interrupts disabled, a
  free with interrupts disabled deleting at once, the merge rule answering yes across
  blocks, `vmap` taking any cache type. Two of these were caught only after fixes found by
  the run:
  - the test build didn't rebuild objects when a layer header changed, so a bug planted in
    `mmzone.h` went untested. The Makefile now tracks header dependencies (`-MMD`).
  - a forged page past a block's array was refused by the table lookup before the bounds
    check, so the bounds check wasn't tested. A forged page that names a live block now
    tests it.

  One planted change, `>=` to `==` in `virt_to_page`'s order test, turned out not to be a
  bug: a block is aligned to its size, so the loop reaches the block's own order at its
  base either way. It was dropped. Not tested: a stale page pointer whose descriptor
  memory the heap has given to a new block (§3.14). `memory.cpp`'s new part passed the
  host syntax check only. `tools/check-linux-blocks.py` (new) finds `vsprintf.c`'s ten
  blocks of Linux's lines identical to the clone.
- **Scatter tables** (§3.14), `tests/host/test_scatterlist.c`, over the layer's pages and
  heap on the fake RAM. The test covers:
  - `sg_alloc_table` at 11 sizes around a page of entries (1 to 5,000): every entry cleared
    and walked, the end marked, `sg_next` to the end, one block for each page-sized part,
    everything given back; no entries refused;
  - `sg_alloc_table_from_pages_segment` against a merge rule the test states itself: one
    block; `max_segment` of 1, 4, 4 and a bit, and 5 pages; an offset and a short size;
    pages out of order and repeated; two pairs of blocks that are neighbours in RAM; 300
    single-page blocks in a row; 40 blocks of 4 in a row, whole and in segments of 3.
    Each entry's pages, walked as `page + n`, are the pages asked for and lie in one
    block. Refused: `max_segment` under a page, or 0, and no pages;
  - every allocation failing in turn, the heap's and then the areas', for tables of 1,
    128, 129 and 389 entries and for one of 300 pages: `-ENOMEM`, the table emptied, and
    no block, heap block or area left;
  - a first append, and a second refused with the table unchanged;
  - `for_each_sgtable_page` from every start, 0 to past the end, over a table of 265
    entries; `for_each_sgtable_dma_page` with an address per entry, and with one DMA
    entry for the whole table; the iterator's entry count; an entry with an offset;
  - after `renku_pages_exit` and `renku_slab_exit`, no block, heap block or area left.

  Not tested: several threads. These functions keep no state of their own, and the
  allocators they call are tested with threads (`test_slab`, `test_page`).

  **Result, 2026-12-06, on the desktop host:** 142,983 checks, 0 failures, in three runs,
  with the seven other tests passing each time. It passed on its first run, so 13 bugs
  were planted, and all 13 were caught:
  - the merge rule answering yes across blocks;
  - appending to entries allowed;
  - no pages accepted;
  - `max_segment` not aligned down;
  - a page-sized part not freed;
  - the chain link counted as an entry;
  - a failed table not freed;
  - a failed part's count not adjusted;
  - the append count taking the link;
  - the page count ignoring the offset;
  - DMA pages counted by the CPU length;
  - the page iterator ignoring its entry count;
  - a chain part one entry short.

  The harness gained failures after a number of allocations have passed
  (`ht_heap_fail_after`, `ht_area_fail_after`). `tools/check-linux-blocks.py` finds the
  six blocks identical to the clone.
- **Time** (§3.15), `tests/host/test_time.c`, on the harness's fake clock in nanoseconds
  (a spin or a sleep moves it on at once, and is counted) and on the real one. The test
  covers:
  - `jiffies`: `INITIAL_JIFFIES` at 0, a jiffy per millisecond, every read fresh, the 32-bit
    wrap at 300 s, the `time_is_*` macros, the clock's far end;
  - the conversions at their limits, with constant and non-constant arguments;
    `ns_to_timespec64` of both signs, including `S64_MIN`;
  - `time64_to_tm` on ten dates, checked against Python's calendar: leap days, 1900, 2100,
    9999, negative times, an offset;
  - `ktime`: monotonic, boot, real, TAI, the fast clock and real seconds; an unknown offset
    warns;
  - every busy wait, against the wait asked of RenkuOS: non-constant ones exactly, constant
    ones rounded up (values computed in Python), products past `u64`, `mdelay`'s loop,
    with interrupts disabled; `udelay` and `ndelay` at least as long on the real clock;
  - every sleep: none for 0, at least `min`, Linux's warning for `max < min`, `fsleep`'s
    three ways and its limits, `ssleep`, a sleep past the clock's range; `msleep` and
    `usleep_range` at least as long on the real clock;
  - interrupts disabled: one warning for each function, then a busy wait of the same time
    and never a sleep (the harness fails a sleep with interrupts disabled).

  **Result, 2026-12-06, on the desktop host:** 296 checks, 0 failures, in three runs, with
  the eight other tests passing each time. 20 planted bugs were all caught, among them:
  `jiffies` without `INITIAL_JIFFIES` or with the wrong jiffy, boot or TAI on the wrong
  clock, each overflow check removed, sleeping with interrupts disabled, `msleep(0)`
  sleeping, `usleep_range` sleeping `max`, and Linux's lines changed in `time.c`
  and `timeconv.c`. One of them, rounding a constant delay down, is caught only by the exact
  values: for the arguments `udelay` and `ndelay` build, the multiplier already rounds up,
  so the wait is never shorter. It would be shorter only for a direct `__const_udelay`
  call with another value. *Not run:* `layer/src/renku/time.cpp` on RenkuOS.
- **Tasks** (§3.16.1), `tests/host/test_task.c`, over the layer's `kmalloc`, with the
  harness standing in for `renku_identity` and the "teams" notices:
  - `current` outside an entry: the static task and one warning;
  - a program's thread: pid, tgid, names, leader, `mm`, pid object, `pid_task`;
  - nested entries, and a reference kept past the last leave;
  - two threads of one program and one of another, at once: one leader, pid object and
    `mm` per program, one task per thread;
  - a program gone with its pid still held: `pid_task` gives `NULL`, the pid still readable,
    and a new program under the same key gets a new leader;
  - a kernel thread: its own leader, `PF_KTHREAD`, no `mm`, gone at its last leave;
  - names: cut at 15, padded, control bytes replaced, a leader's renamed on exec;
  - the interrupt task, nested, and its two warnings;
  - each failure: identity, the leader's allocation, the task's after the leader's, a
    kernel leader's, interrupts disabled;
  - two thread ids in one bucket of the map (the harness gives a thread another id);
  - 12 threads of 4 programs, 3,000 rounds each, nested at random, then every program
    gone: the heap back where it was;
  - exit with a program still referenced: reported, and the heap back where it was.

  **Result, 2026-12-06, on the desktop host:** 170 checks, 0 failures, in three runs, with
  the nine other tests passing each time. 20 planted bugs were all caught. Among them:
  - names not cleaned, a found leader not referenced, an inner leave ending the entry;
  - `pid_task` ignoring a gone program, a removed program left in the map;
  - a task looked up by bucket without its id, an identity failure ignored;
  - the interrupt handler given the interrupted thread's task, a leak at exit not reported.

  The first runs missed two of them, and the test was strengthened:
  - a lookup that ignored the id: until two ids were made to share a bucket;
  - an identity failure ignored: the next check refused it too, so the test now also
    requires no warning.

  *Not run:* `layer/src/renku/task.cpp` on RenkuOS, and so the "teams" service itself.
  `get_task_comm` is not tested (§3.16.1, as built).
- **Waits** (§3.16.2), `tests/host/test_wait.c`, over the layer's tasks and `kmalloc`,
  with the harness standing in for RenkuOS's condition variables (timeouts, signals and
  kills), the preemption count and `thread_yield`:
  - `schedule_timeout`: running (no wait, all the time left), a timeout (0 left, running
    after), woken 3 jiffies late (0 left, not negative), negative (Linux's message, the
    caller, 0), 0, `MAX_SCHEDULE_TIMEOUT` and `MAX_SCHEDULE_TIMEOUT - 1` (no timeout),
    2⁶⁴/1000 + 1 jiffies, whose µs product would wrap to 384 µs (no timeout), an early
    wake (time left), a real 20-jiffy timeout;
  - wakes: a state that doesn't match leaves the task asleep; a second wake does nothing;
    a wake from the harness's interrupt handler, with `in_interrupt()` true there; a late
    wake to a task kept by `get_task_struct` after its thread left, then freed at the last
    reference;
  - signals: interruptible with a signal before (no wait), killable with a signal (waits)
    and with a kill (no wait), uninterruptible with a kill (waits), a signal or a kill
    during the wait, `signal_pending` of another task (a warning, and "pending");
  - wait queues: `wait_event` with a wake but not the condition, `wake_up_interruptible`
    leaving an uninterruptible waiter asleep, three exclusive waiters (`wake_up` wakes one,
    `wake_up_all` the rest), `wait_event_interruptible_locked`, `wait_event_timeout`'s three
    results, `-ERESTARTSYS` with the waiter off the queue;
  - completions: counted before the wait, `complete_all` and `reinit_completion`,
    `try_wait_for_completion`, a timeout, interruptible and killable `-ERESTARTSYS`, a
    killable wait going on through a plain signal, `complete` waking one of three waiters
    and `complete_all` the rest;
  - no missed wake: 4 pairs of threads, 20,000 rounds each, handing over through a wait
    queue and two completions, joined with a time limit;
  - sleeping where the thread may not block (interrupts disabled, preemption disabled): one
    warning per caller, no RenkuOS wait, at most a jiffy of busy waiting, running after,
    and neither a warning nor a busy wait when already running;
  - `preempt_disable`: nesting, the reschedule only at the outermost enable, `GFP_ATOMIC`
    from the reserve inside and `GFP_KERNEL` refused with a warning;
  - `drm_syncobj.c:490-509`'s loop, woken by `wake_up_process`; `yield`, and none with
    interrupts disabled; `cond_resched` returning 0.

  **Result, 2026-12-06, on the desktop host:** 196 checks, 0 failures, in three runs, with
  the ten other tests passing each time. 18 planted bugs in the layer's waits were all
  caught, and a full run of `mutations.tsv` caught all 118. Among the 18:
  - a wake that ignores the state, or doesn't notify;
  - a pending signal that doesn't stop the sleep; a killable wait ended by any signal; an
    uninterruptible wait ended by a kill;
  - the timeout in µs instead of jiffies; a huge timeout wrapping into a short wait; the
    time left not clamped at 0;
  - blocking where the thread may not; a warning every time; no busy wait, or one that
    misses a wake;
  - `yield` with interrupts disabled; preemption disabled counted as "may block".

  Three are caught only by the 300-second limit, as hangs: a wake that doesn't notify, a
  running task that sleeps, and a negative timeout that sleeps.

  The first run missed three of them, and the test was strengthened:
  - **The wrapping timeout.** `MAX_SCHEDULE_TIMEOUT - 1` jiffies happens to wrap to
    −2,000 µs, which reads as "no timeout". 2⁶⁴/1000 + 1 jiffies wraps to 384 µs, and is
    now tested.
  - **The clamp.** The fake clock never ran past a deadline; the harness can now wake a
    timeout late.
  - **A busy wait that ignores a wake.** It is now checked that a task already running
    doesn't busy-wait.

  Two rows were broken, and were rewritten:
  - one bug left a function unused, and so didn't build;
  - one row held a C string's `\n`, which `mutate.py` reads as a newline.

  The first runs found three faults, all in the test or the layer's headers, not in the
  waits:
  - the `cond_resched` block cut short (§3.16.2, as built);
  - a killable wait on the test's own thread with only a plain signal pending, which
    rightly never ended;
  - the compiler inlining and tail-calling the test's sleeper, so that two sleeps had two
    return addresses.

  *Not run:* `layer/src/renku/sched.cpp` on RenkuOS, and so RenkuOS's own condition
  variable, signals and preemption count. `swait.c` is tested only through completions,
  which are built on it (`completion.c:29`, `:80`, `:97`); no imported driver file calls it
  directly (a search of the imported `drivers/` for `swait`, `swake_up` and `simple_wait`
  found none).
- **Kernel threads** (§3.16.3), `tests/host/test_kthread.c`, over Linux's `kthread.c` blocks
  and the layer's own, with the harness standing in for RenkuOS's threads: a pthread per
  spawn, held until resumed, and calls that record each thread's priority, name, resume
  and join.
  - create: the thread spawned and resumed, at normal priority, named with the whole name
    while `comm` keeps 15 bytes, `PF_KTHREAD`, no `mm`, asleep; the function not run before
    the first wake, and an interruptible wake not ending that wait (`kthread.c:412`);
  - the function runs as the task, may block, and its result comes back from
    `kthread_stop`;
  - a stop before the first wake: `-EINTR`, the function never run, as on Linux
    (`kthread.c:432-433`);
  - a stop during `wait_event_interruptible_timeout`: `-ERESTARTSYS`, with a signal pending
    but not a fatal one (`kthread.c:758`);
  - a thread that returns on its own: ended but not joined, then joined at the next create,
    with its task and record freed;
  - failures: a failing spawn, no memory for the record and no memory for the task each give
    `-ENOMEM` and leave the heap where it was; a create with interrupts disabled warns, gives
    `-ENOMEM` and spawns nothing;
  - `sched_set_fifo`: real-time display priority;
  - the layer's exit with a thread still running: reported by name and id, and waited for;
  - kthread workers: the name and priority, works in order on the worker's task, a pending
    work not queued twice, cancelling a pending work (true, never run) and a running one
    (false, after it returns), flushing the running work, and destroy flushing, stopping and
    joining.

  **Result, 2026-12-06, on the desktop host:** 98 checks, 0 failures, in three runs. 10
  planted bugs were all caught (below, with the timers').
- **Timers** (§3.16.3), `tests/host/test_timer.c`, over Linux's `timer.c` blocks and the
  layer's timer thread, with the harness's threads, clock and interrupt handler:
  - the thread: started by `renku_timer_init`, a kernel thread at real-time priority, named
    "amdgpu timers"; a timer armed before it starts fires;
  - firing: never before its jiffy, several times; the callback in `in_interrupt()` but not
    `in_hardirq()`, with preemption disabled and interrupts enabled; not pending after;
  - Linux's returns: `mod_timer` 0 or 1, the same expiry, `timer_delete` and
    `timer_delete_sync` 1 or 0; a deleted timer doesn't fire; `add_timer` of a pending timer
    warns and leaves it;
  - order: an earlier timer armed while the thread waits for a later one, and a later one
    armed after an earlier one, each firing within 5 s (the later is 10 s away);
  - shutdown: deleted, and `mod_timer` never arms it again;
  - callbacks: re-arming itself four times, freeing its own timer, an IRQSAFE timer called
    with interrupts disabled, and `timer_delete_sync` from another thread waiting until a
    running callback returns;
  - misbehaving callbacks: a sleep warns and busy-waits; a preemption leak and interrupts
    left disabled are each warned about and repaired, and the next timer still fires;
    `timer_delete_sync` in the interrupt handler warns unless the timer is IRQSAFE;
  - wakes: a wake that wakes a task asks RenkuOS to reschedule, one that wakes nothing
    doesn't, and one under a spinlock, with interrupts disabled, is asked but does nothing,
    as `scheduler_reschedule_if_necessary` does (`kscheduler.h:127-141`);
  - exit: a pending timer reported, the thread joined, and the heap empty.

  An await that times out ends the test at once (`ht_stop`), as every later scenario needs
  timers that fire.

  **Result, 2026-12-06, on the desktop host:** 191 checks, 0 failures, in three runs, with
  the twelve other tests passing each time. 18 planted bugs in the timers, the callback
  mark and the wake were all caught, and with the kthreads' 10, the 28 new rows of
  `mutations.tsv`; a full run of the table caught all 146 (three of them, all in the waits, only as hangs, as before). Among the 28:
  - kthreads: the function run before the first wake, or after a stop that came before
    it; the result not stored; finished threads never joined; a create where the thread
    may not block; a failed spawn leaking its task; `sched_set_fifo` leaving normal
    priority; a stop that isn't a signal, or is a fatal one;
  - timers: firing a jiffy early, or at the end of the jiffy before (`clock.c`); a new
    earliest timer not notified; the list not sorted; a shut-down timer armed again;
    `timer_delete` leaving it pending, `timer_delete_sync` not waiting; `mod_timer`'s two
    returns; an IRQSAFE callback with interrupts enabled; a preemptible callback; a
    preemption leak not repaired; the callback not marked, or every callback marked hard;
    the hard-interrupt check gone; a timer pending at exit not reported;
  - a wake without the reschedule.

  The first run of the 28 found faults in the rows and the tests, not in the layer:
  - three rows didn't run: two held a C string's `\n`, which `mutate.py` reads as a
    newline, and one deleted the only use of a variable, so `-Werror` refused the build.
    They were rewritten;
  - "earliest not notified" was caught only by the 300-second limit, as a hang: each
    await then waited its 30 s. Hence `ht_stop`; the bug now fails in 30 s;
  - once rewritten, "create where it may not block" was missed: the create went on, and
    `kzalloc` refused with its own warning, so the outcome was the same. The test now
    requires the layer's own warning, which comes before anything is joined or allocated.

  *Not run:* `layer/src/renku/thread.cpp` on RenkuOS, and so RenkuOS's own spawn, join,
  priorities and reschedule. How far the µs and ns clocks drift apart (§11). The timers'
  lateness on RenkuOS, which the host's scheduler doesn't model.
- **RCU and SRCU** (§3.16.4), `tests/host/test_rcu.c`, over `sections.c`, `rcu.c`, the
  counting headers, and the layer's kthreads, timers and waits, with the harness's CPUs:
  - a grace period waits for a reader in each kind of section: `rcu_read_lock`,
    `preempt_disable`, `local_bh_disable`, `spin_lock`, `spin_lock_irqsave`,
    `local_irq_save`, the interrupt handler, and `rcu_read_lock` after a
    `preempt_disable` and a spinlock nested in it have ended; it ends once the reader
    leaves, and the reader gets no warning;
  - it doesn't wait for a reader on another CPU that began after it;
  - a reader that keeps leaving and coming back is seen to have left;
  - a reader that blocks inside and comes back on another CPU is still waited for, is
    warned about once at its end ("left its CPU"), and is counted out on its first CPU: the
    next grace period ends, and no depth went below 0;
  - callbacks: three in order, in the "amdgpu rcu" kthread, with the soft mark,
    preemption disabled and interrupts enabled; one held while a spinlock reader is
    inside; one from the interrupt handler; a preemption leak warned about and repaired,
    the next callback's count as before; a `func` of 24 refused with a warning, and
    nothing queued;
  - `kfree_rcu` with the head at offset 0 and at 800, freed after a barrier and not
    before; a head 4096 bytes into the object refused, and the object not freed; headless
    `kvfree_rcu_mightsleep`, freed; and, with a reader inside, not returning and not
    freeing until it leaves;
  - a stress test: four readers in four kinds of section follow a pointer that a writer
    replaces 3,000 times, freeing the old object with `call_rcu`, whose callback poisons it
    before `kfree`. No reader saw the poison, the readers ran over 1,000 sections, and the
    heap came back to where it was;
  - SRCU: `synchronize_srcu` with no readers returns; with a reader sleeping inside, it
    waits; after the flip, a new reader is on the other index and isn't waited for; an
    index of 7 and a cleanup with a reader inside are each warned about; a struct made
    with `init_srcu_struct` works and cleans up;
  - a section left that was never entered: warned about, and the next grace period ends;
  - exit: a queued callback runs at `renku_rcu_exit`, a second exit does nothing, the
    RCU and timer threads are joined, and the heap is empty.

  A grace period, an `rcu_barrier` or an SRCU flip that doesn't come within 30 s ends the
  test (`ht_stop`): each barrier runs in a thread joined with that limit.

  **Result, 2026-12-06, on the desktop host:** 3,143 checks, 0 failures, in three runs of
  the whole suite, with the thirteen other tests passing each time. The 25 new rows of
  `mutations.tsv` (sections, the counting headers, the interrupt handler, RCU, SRCU) were
  all caught. The full table (171 rows) was not rerun for this part: the existing tests,
  which the counting headers touch, passed unchanged instead. The first run of the 25 found:
  - one row that didn't build (it called a function the layer hasn't got), rewritten;
  - two rows caught only by the 300-second limit, as hangs. Both were the test's
    `rcu_barrier` waiting without a limit for RCU that had stopped. One of the two showed a
    fault in the layer, the depth repair that didn't move `exits` (as built, above). Each
    barrier now runs in a thread joined within 30 s, and both rows fail at once.

  *Not run:* RenkuOS's side (`log.cpp`'s CPU count passed the host syntax check only);
  the races in §11; the stall warning.
- **Hrtimers** (§3.16.3, step 2), in `tests/host/test_timer.c`, on the timer thread:
  - a hard timer (the default) fires never before its soft expiry, ten times at random
    delays of 0.2 to 3 ms, relative to the time it was started; on the timer thread, with
    `in_hardirq()`, interrupts and preemption disabled; inactive after;
  - a soft one (`HRTIMER_MODE_REL_SOFT`): `in_interrupt()` only, interrupts enabled;
  - `HRTIMER_RESTART` with `hrtimer_forward_now`, as `drm_vblank.c`'s: five runs, overruns
    counted, then inactive;
  - `hrtimer_try_to_cancel`: 1 for a queued timer, then 0; −1 while the callback runs, with
    `hrtimer_active` true; `hrtimer_cancel` from another thread waits for the callback;
  - DRM's loop (`drm_vblank.c:2238-2239`) on a timer that restarts each millisecond ends
    with it inactive, and no callback after;
  - an absolute `CLOCK_REALTIME` timer: refused with a warning at setup and at start, never
    armed; a relative one fires, silently;
  - an hrtimer 1 ms away wakes the thread waiting for a jiffy timer 10 s away;
  - a callback that frees its hrtimer;
  - no atomic section left open after hard callbacks, nor after an IRQSAFE timer (above);
  - exit: a pending hrtimer reported with the pending timer.

  **Result, 2026-12-06, on the desktop host:** 276 checks (with the timers'), 0 failures, in
  three runs. Six new rows, all caught: `try_to_cancel` dequeuing a running timer,
  `hrtimer_active` false while running, a hard callback with interrupts enabled, a timer
  re-queued without `HRTIMER_RESTART` (one that freed itself would be touched), a pending
  hrtimer at exit not reported, and a hard callback's section left open. That last row
  was first missed: `test_misbehaving`, which runs earlier, leaves a section open on
  purpose, on the same CPU. The hrtimer tests now run before it.
- **Workqueues** (§3.16.3, step 2), `tests/host/test_workqueue.c`, over `workqueue.c` and
  the layer's kthreads, timers, RCU, tasks and waits:
  - init: the ten system queues, the BH queues NULL; `WQ_BH` refused with a warning;
  - one item: runs on a worker kthread named as Linux's ("amdgpu kworker/u0:N"), in a task,
    preemptible, interrupts enabled, `current_work` its own; queued again while running,
    then not while pending; `work_busy` running, pending, then idle; `flush_work` waits
    (true), then returns false when idle; never two runs at once;
  - an ordered queue runs 20 items in order, one at a time; a queue with `max_active` 2
    runs six items never more than two at once; three items blocking on `system_dfl_wq`
    all run at once, so the pool made workers for them;
  - delayed work: not before its 5 jiffies; not queued twice; `mod_delayed_work` false
    when idle, true when pending; `cancel_delayed_work` of a pending one true, and it never
    runs; `flush_delayed_work` runs it at once;
  - `cancel_work_sync` from another thread waits for a running item;
  - `disable_work` and `enable_work`: no queueing while disabled;
  - `flush_workqueue` waits for every item; `destroy_workqueue` drains;
  - a `WQ_MEM_RECLAIM` queue's rescuer thread is made, and ends with the queue;
  - exit: a queue left is reported; flushing it afterwards warns, as Linux's does; every
    worker ends and is joined; RCU's and the timers' exits; the heap empty.

  **Result, 2026-12-06, on the desktop host:** 125 checks, 0 failures, in three runs; all
  fifteen host tests pass. Four new rows, all caught: queueing while pending, a dying
  worker never freed, a woken task's reference kept, and `cancel_work_sync` not waiting.
  The first runs found the timer thread's open section (§3.16.3, as built, step 2), and
  three faults in the test, not the layer (a racy check of `flush_work`'s return, and the
  two Linux warnings above). The full table (184 rows) was not rerun; the rows of
  `timer.c` were each checked to still apply, and one, stale since §3.16.4, was repaired.

  *Not run:* a rescuer running work, which needs worker creation to fail while the test's
  other allocations go on; the idle workers' cull after five minutes; flush colours
  wrapping past 16 flushers; any of it on RenkuOS.
- **rw semaphores, `rwlock_t`, seqlocks and rate limits** (§3.16.5),
  `tests/host/test_rwsem.c`, over Linux's `rwsem.c`, `seqlock.h` and `ratelimit.c`, and
  the layer's `rwlock.h` on the harness's model of RenkuOS's `rw_spinlock`:
  - rw semaphores: readers share; a writer is kept out by a reader, and gets in after it;
    a read trylock fails while a writer waits, and under a writer; with interrupts off, a
    read trylock fails or succeeds without blocking or a warning; a read lock taken by a
    thread that ended is released by another with `up_read`; `downgrade_write` lets a waiting reader
    in and keeps a writer out; a statically defined one;
  - failure paths: a killed writer and a killed reader both return `-EINTR`, while
    another signal doesn't end the wait; the lock is still held, no waiter is left, and a
    later writer gets in;
  - the handoff: a writer gets in under a stream of readers;
  - `rwlock_t`: interrupts off while held and back after, the section counted; the
    `irqsave` forms keep the state before, also released out of order; readers share; a
    writer is kept out until the last reader leaves; the trylocks; the guards; no CPU
    left inside a section;
  - seqlocks: a reader that overlaps a writer thread's updates of two values never sees
    them differ, and retries;
  - rate limits: the burst of 3, then suppression, then "3 callbacks suppressed" after the
    interval; an interval of 0 never limits; `printk_ratelimit` lets 10 through;
  - exit: the heap empty.

  **Result, 2026-12-07, on the desktop host:** 78 checks, 0 failures, in three runs; all
  sixteen host tests pass. Six new rows, all caught: a read trylock that ignores a
  writer, a killed reader left in the queue, a write `rwlock_t` that doesn't exclude, an
  `rwlock_t` section left open at unlock, a woken task's reference kept in `wake_up_q`, and
  a rate limit that never limits. The full table (190 rows) was not rerun.

  *Not run:* writer starvation of `rwlock_t` (the harness's model, like RenkuOS's lock, has
  no writer priority, so a test would only show the model); a reader stream long enough to
  reach `RWSEM_WAIT_TIMEOUT` (the handoff came sooner); real-time priorities; any of it on
  RenkuOS.
- **Per-CPU variables, xarray, idr and the radix tree** (§3.17),
  `tests/host/test_xarray.c`:
  - per-CPU: CPUs 0 and 1 have distinct copies, both from the template's initial value,
    neither the template, which stays as it was; `per_cpu` reads each; a 64-byte aligned
    variable keeps its alignment on every CPU; under `preempt_disable`, `this_cpu_ptr` is
    the holding CPU's and `this_cpu_write`/`this_cpu_inc` work; two threads with
    preemption disabled at once hold different CPUs and see their own copies;
  - `local_lock` keeps the thread on its CPU;
  - constructor: run at each allocation, also after the object was changed and freed;
    `__GFP_ZERO` with one warns once; `SLAB_PANIC`'s failure is `NULL` and a warning
    naming the cache (failure path);
  - hotplug: `CPUHP_OFFLINE` and no name `-EINVAL` silently, as Linux's; an ONLINE state,
    `invoke`, a dynamic state refused with warnings; a state recorded, then `-EBUSY`;
  - the radix tree's start with the cache's allocation failing: `-ENOMEM`; the next
    start works, without a warning (failure path);
  - xarray: store and load at 5 and 2^40, erase, marks and `xa_for_each_marked`,
    `__xa_store` with `GFP_ATOMIC` under `xa_lock_irqsave`, `xa_for_each`, `xa_destroy`;
    `xa_alloc` within a limit of three, `-EBUSY` when full, reuse after erase;
    `xa_alloc_cyclic` in order and wrapping, `__xa_alloc_cyclic`'s 1 on a wrap;
  - idr: `idr_alloc` from 1, `idr_find`, `idr_replace`, `-ENOSPC` when the range is
    full, `idr_for_each`, `idr_remove`; 300 rounds of `idr_preload`, `spin_lock`,
    `idr_alloc(GFP_NOWAIT)`, as `drm_gem.c:495-501`, with this CPU's preloads filled;
    `idr_destroy`; ida: alloc, a range of one, full, free, `ida_destroy`;
  - radix tree: insert at four indices up to 2^30, `-EEXIST`, tags, gang lookup by tag,
    tag clear, lookup, delete, empty;
  - exit: RCU ends, each hotplug teardown ran once for every CPU, the cache destroyed,
    the per-CPU copies freed; the heap empty.

  **Result, 2026-12-07, on the desktop host:** 107 checks, 0 failures, in three runs; all
  seventeen host tests pass, three times. Five new rows, all caught: a per-CPU offset
  not applied, the per-CPU copies never freed, a constructor not run, a teardown not run
  at exit, a failed start keeping its hotplug state. The full table (193 rows) was not
  rerun.

  *Not run:* a preload taken outside the local lock, and a node freed without RCU: both
  would be changes to Linux's own files, and a use after free needs a reader racing the
  free, which the host can't make reliably; a disabled CPU; the atomic reserve drained
  by handle allocations (§3.17, threats); any of it on RenkuOS.
- **Devices, kobjects, managed resources, modules and firmware** (§3.18.1):
  - `tests/host/test_device.c`: a kobject released once, at the last put, the child before
    the parent it holds; a put of an uninitialized kobject warns and releases nothing
    (failure path); `device_add` takes the parent twice (device and kobject) and
    `device_del` drops both; a parent unregistered first goes at its child's
    `device_del`; a device with no name is refused with `-EINVAL` and released by its put
    (failure path); `init_name` becomes the name; managed resources released in reverse
    at `device_del`, a group alone and in reverse, and an action that can't be added run
    at once with `-ENOMEM` (failure path); `dev_printk`'s prefix with no bus or class, a
    class, and a bus; a class or bus registered twice `-EEXIST` (failure path), again
    after unregistering, and `class_release` called once; the heap empty at the end;
  - `tests/host/test_module.c`, over fake modules built with the layer's `module_init`,
    `module_exit` and `THIS_MODULE` (`tests/host/modules/`) and the table
    `gen-modules.py` writes from them: built-ins first and each module after its
    dependencies, from rows out of order with a `-` in a name; an init and exit only
    where defined; `THIS_MODULE` the module's own entry; a second start refused with a
    warning; a stop refused with `-EWOULDBLOCK` at a referenced module, the later ones
    stopped and the earlier ones kept, then finished after the put; a failing init: its
    exit not run, the earlier ones stopped in reverse, the error returned and `-EEXIST`
    given as `-EBUSY` (failure paths); an init returning 1 logged and kept;
  - `tests/host/test_gen_modules.sh`: the generator refuses, with its message and no
    table written, a module missing from the table, a built-in using `THIS_MODULE`, a
    cycle, an unknown dependency, an init or exit defined twice, an unfixed name, and a
    built-in with a dependency;
  - `tests/host/test_firmware.c`, with a fake RenkuOS side: a file's data and size, its
    handle returned at release, `release_firmware(NULL)`; the nowarn and direct variants
    ask for an optional file; no `firmware_p`, no name and an empty name `-EINVAL`, the
    loader not asked; each of the bridge's codes as its errno, `*firmware_p` NULL after
    each failure even when set before; a spinlock held: a warning, `-EINVAL`, the loader
    not asked; no memory: `-ENOMEM` (failure paths); the heap empty at the end.

  **Result, 2026-12-07, on the desktop host:** `test_device` 58 checks, `test_module` 61,
  `test_firmware` 34, `test_gen_modules.sh` 7, 0 failures; the whole suite (twenty host
  tests and the script) run three times, each exiting 0, with all 21 reporting 0
  failures. Six new rows, all caught: a kobject
  never released, a child not holding its parent, `device_del` keeping managed resources,
  a module stop ignoring a reference, a failed firmware request leaving `*firmware_p` set,
  and firmware loaded where blocking is not allowed. The full table was not rerun.

  *Not run:* a release run twice (the harness would see the double free only as a
  warning from `kfree`, not as the release itself); uevents, which only log; the
  generator on real module objects, which don't compile yet (the census); any of it on
  RenkuOS.
- **I2C** (§3.18.2), `tests/host/test_i2c.c`, with fake adapters over the layer's
  devices, idr, completions and RCU: the first adapters get 0 and 1 and `i2c-0`, the
  default timeout of one second, Linux's bus and type; a number reused after removal; a
  numbered adapter its number, `-EBUSY` when taken (logged), and `-1` a dynamic number;
  deleting an adapter never added does nothing; refused with nothing allocated and no
  number taken: no name (warning), no algorithm (logged), Host Notify and bus recovery
  (warnings), and before the core starts or after it stops (`-EAGAIN`, warning) (failure
  paths); a managed adapter removed at its parent's `device_del`, its number free again;
  `i2c_del_adapter` still waiting 50 ms while another reference is held, and ending at
  its put; the bus lock held during the transfer and released after, and an adapter's
  own lock operations used once each in its place; `-EAGAIN` retried up to `retries`,
  another error not retried, and many retries stopped at the timeout (the 11th call, with
  10 jiffies of timeout and 1 ms a call on the fake clock); each of ten quirks refused
  with its message and without calling the hardware, and a transfer within them sent;
  no messages and none at all `-EINVAL` with a warning each, a suspended adapter
  `-ESHUTDOWN` with one warning for two transfers, then sent once resumed, an adapter
  without `master_xfer` `-EOPNOTSUPP`, `i2c_new_client_device` refused with a warning
  (failure paths); the heap empty at the end.

  **Result, 2026-12-07, on the desktop host:** `test_i2c` 98 checks, 0 failures; the
  whole suite (21 host tests and the generator script) run three times, each exiting 0,
  with all 22 reporting 0 failures. Four new rows, all caught: quirks not checked, the
  bus lock not taken, a removal that doesn't wait for the last reference, and retries
  without the timeout. The full table was not rerun. Two test errors were found and
  fixed on the way: the combined-message quirks need `I2C_AQ_COMB` with them, as
  Linux tests it (`i2c-core-base.c:2194`); and the heap count mid-test needs RCU's
  deferred frees run (§3.18.2, as built).

  *Not run:* the atomic transfer path (`system_state` past running, which only the reboot
  hook sets); a transfer racing a removal; an adapter's own `trylock_bus`; any of it on
  RenkuOS, or on a real bus.
- **PCI, step 1** (§3.18.3), `tests/host/test_pci.c`, with a fake PCI module (a config
  space in memory with power management, PCI Express and MSI capabilities and an extended
  capability, a `pci_info`, a reservation) and the harness's `renku_map_physical`, which
  maps fresh memory and records the range and the type. The values are test values laid
  out as a discrete GPU's could be, not read from a card. Checked: the `pci_dev` from the
  `pci_info`: a 16 GiB 64-bit prefetchable BAR from two slots, its high slot empty, a
  second 64-bit BAR, an I/O BAR, a 32-bit BAR, the ROM (read-only, decoding off), class,
  revision, header type with the multi-function bit, subsystem, the name `0000:03:00.0`,
  domain 0, 4,096 bytes of config space, the PCI Express capability as an endpoint, the
  32-bit DMA masks, the driver set; capabilities and an extended capability found, absent
  ones 0; config reads and writes reach the module once each; misaligned reads and writes,
  and accesses past the config space, across its end and before it, refused without
  asking the module (failure paths); a list that loops ends within the walk's limit; a
  conventional device's config space ends at 256 bytes, and its unassigned BAR fails the
  enable with nothing turned on (failure path); enabling sets memory and I/O decoding and
  clears INTx disable, a second enable only counts; mastering on and off; the first
  disable keeps the device enabled and mastering, the last stops mastering; binding gives
  probe the table entry; a card reserved elsewhere is neither probed nor touched
  (`-EBUSY`); no match is `-ENODEV`, unreserved, nothing left; a failed probe releases the
  managed resources while the driver is still set, frees the device and unreserves, and
  nothing is mapped afterwards; a failed probe that left the card mastering is disabled
  with a warning; a second bind is refused; remove runs the driver's remove, releases, and
  disables a card left mastering with a warning; unregistering the driver unbinds; a
  driver registered before the bus, or twice, is refused (failure paths); `ioremap` of
  each BAR kind with UC, WC and WB areas at the right page and offset, an unaligned start,
  the ROM BAR, `memremap`; `readl`, `readq`, `memcpy_toio`, `memcpy_fromio`, `memset_io`
  through a mapping; past a BAR, across its end, an I/O BAR and RAM refused with a warning
  each; a zero size and a wrap refused without one; `iounmap` of an address `ioremap`
  never gave warns; every area deleted; nothing mapped once the card is unbound (failure
  paths); the heap back where it was after the tests, and empty at the end.

  **Result, 2026-12-07, on the desktop host:** `test_pci` 153 checks, 0 failures; the
  whole suite (22 host tests and the generator script) run three times, each exiting 0,
  with all 23 reporting 0 failures. Four new rows, all caught: `ioremap` outside a BAR
  allowed, managed resources kept after a failed probe, mastering left on after unbind,
  and a misaligned config access allowed. The full table was not rerun. Two test errors
  were found and fixed on the way: Linux leaves the value untouched on a misaligned
  access (`access.c:43-44`), where the test expected all ones; and the planted bug of
  managed resources kept after a failed probe was first missed, because the layer's
  `device_del` releases what is left (`core.c:3980`). The test now checks that they go
  while the driver is still set, as Linux's driver core orders it (`dd.c:597`, then
  `:601`).

  *Not run:* anything on RenkuOS or a card: the RenkuOS side (`pci.cpp`,
  `renku_map_physical`) passed the host syntax check and the VM build only; a type
  conflict from `map_physical_memory`; a mapping left after remove (it only logs);
  `pcie_capability_*` beyond what setting the device up reads; a config access racing an
  unbind.
- **PCI, step 2: the interrupt** (§3.18.3), `tests/host/test_irq.c`, with the shared fake
  PCI module (`tests/host/fake_pci.c`, which `test_pci` now uses too): its MSI calls as the
  module does them (`enable_msi` sets the INTx disable bit), and vectors whose handlers run
  under a lock of their own, as RenkuOS's do. Kept short (lighter testing). Checked: MSI
  gives one vector, the INTx disable bit set, `dev->irq` the MSI entry's and
  `pci_irq_vector(dev, 1)` refused; the handler on the MSI vector, edge-triggered, reached
  from it in an interrupt with interrupts disabled, with its number and cookie; an MSI
  vector counts as handled even when the handler says not; two disables, two interrupts,
  and the handler runs once, at the last enable; an unbalanced enable warns; `disable_irq`
  from the handler on itself warns and returns; `free_irq` gives the name and empties the
  vector, a second one warns; freeing the vectors turns MSI off and gives INTx and its
  number back. INTx: `pci_alloc_irq_vectors` clears the INTx disable bit; the handler on
  the line's vector, level-triggered, `IRQ_NONE` passed on; a disable sets the device's
  INTx disable bit, disables nest, the last enable clears it, and the handler doesn't run
  meanwhile; a request after a free starts enabled. The four rules: a RenkuOS vector number
  and 0 refused, and the handler only on the device's own vector; `disable_irq` on another
  thread returns only after a handler running there has (50 ms with it held, then
  released); remove that left MSI and its handler, and a failed probe that left them, or
  an INTx handler, leave nothing on a vector, each with its warnings. Failure paths:
  `IRQ_NOTCONNECTED`, shared without a cookie, no handler, a thread function (warns), a
  failed install and a request after it, a second handler (`-EBUSY`), freeing with the
  wrong cookie (warns), `enable_irq` and `disable_irq` of an unknown number; two MSI
  vectors (`-ENOSPC`), `PCI_IRQ_MSIX` alone (`-EINVAL`), an affinity (warns), a failed MSI
  setup alone (`-ENOSPC`) and with INTx allowed (INTx), a device without MSI; a config
  write into the MSI address refused with a warning, the register unchanged; the heap back
  where it was.

  **Result, 2026-12-07, on the desktop host:** `test_irq` 143 checks, 0 failures, run
  twice; `test_pci` 153 checks, 0 failures; the whole suite (23 host tests and the
  generator script) run once, each reporting 0 failures. Four new rows, all caught: a
  handler installed on the vector of the number asked, a handler left after unbind,
  `disable_irq` not waiting for a running handler, and INTx not masked while disabled.
  Only those rows ran. One test error was found and fixed: the test's driver asked for MSI
  without enabling the device, and Linux refuses MSI outside D0 (`msi.c:428`), as the
  layer does; it now enables the device first, as amdgpu does.

  *Not run:* anything on RenkuOS or a card: the RenkuOS side (`pci.cpp`'s MSI calls, the
  handler and its installation) passed the host syntax check and the VM build only;
  `free_irq` from an interrupt; MSI asked for while already on; `min_vecs` 2 with INTx
  allowed; an interrupt racing `free_irq` or a replay; the whole suite three times.
- **DMA mapping** (§3.18.3, step 3), `tests/host/test_dma.c`, on the fake RAM (8 GiB, so
  the required mask is 33 bits): masks below 32 bits refused, 32, 44 and 64 accepted, no
  `dma_mask`; the required mask, `dma_addressing_limited`, `dma_max_mapping_size`; a page
  mapped whole and to its block's end; refused past the block's end, at a wild offset, at
  size 0, for a page not the layer's, as device memory, above the mask; a mapped block not
  freed; an unmap of nothing; device memory through `dma_map_resource`, and above the
  mask; a scatter table mapped, and one with an entry above the mask unwound with `-EIO`
  (its first block then freed); coherent memory of order 2 below 4 GiB, zeroed, a block,
  not vmalloc space; `__free_pages` of it and frees with a wrong size, handle or address
  refused; above 4 GiB with 44 bits; the retry below 4 GiB for a mask between; 0 bytes,
  `DMA_ATTR_NO_KERNEL_MAPPING`, 8 MiB quietly, no coherent mask; `dma_map_single` of
  vmalloc memory refused by the header's check, of a block mapped; `is_vmalloc_addr`
  inside, at the last byte and past vmalloc and `vmap` areas, false for blocks, the heap
  and NULL; a `vfree` with interrupts off taking the range out at once; nothing left.
  `test_pci` gained the DMA parameters and `ioremap`'s range, an unaligned start's whole
  page. **Result, 2026-12-07, on the desktop host:** `test_dma` 98 checks, `test_pci` 156,
  0 failures; the whole suite once, 26 tests and the generator script, 0 failures. Four
  planted bugs, caught: `is_vmalloc_addr` only at a start, a page mapping not held to its
  block, a block freed while mapped, the mask not checked.

  *Not run:* anything on RenkuOS or a card; DMA mappings from several threads at once;
  `dma_map_sg_attrs`' callers other than through a table; the free of coherent memory
  with interrupts disabled.
- **PCI, step 4: the topology, saved state, ROM, power and link** (§3.18.3),
  `tests/host/test_pci_state.c`, with the fake module's bridges (a root port on bus 0, a
  switch's upstream and downstream ports, AMD's IDs as on the RX 9060 XT) and the card's
  audio function in its list, and the harness's content for device memory (the ROM): the
  chain, `pci_upstream_bridge`, `pcie_find_root_port`, `pci_is_root_bus` and the parents;
  a bridge pointing back up, two bridges to a bus and a bridge off its primary bus each
  stop it with a warning, a bridge of the wrong class leaves the card on a root bus of
  its own, no bridges is quiet, and the card binds each time; a bridge's read works, its
  write warns and never reaches the module; lookups by slot (function 1 absent), class,
  base class and vendor, the references given back; amdgpu's save of the switch's ports,
  reads only; save, change and restore of the card (header, PCI Express, LTR), nothing
  written to a bridge; MSI registers unchanged, quiet, changed, a warning and no write;
  the card's L1 substate registers not restored; store and load, and a load into a device
  without the saved capability; the ROM's true size over two images, decoding on and off
  again, a bad signature, a data structure past a 2 KiB ROM's end, an image past the BAR
  clamped, an unassigned ROM BAR refused without a write; resizable BAR sizes, the
  maximum, a resize refused without a write, the restore writing the BAR's size; the PM
  capability and D0, a change refused with a warning, wake-up and reset refused, nothing
  written; pending transactions, clear and set (the full 700 ms); a card in D3hot not
  bound; link speed and width, the narrowest link, atomics allowed and refused by the root
  port, a switch port and egress blocking; nothing left. **Result, 2026-12-07, on the
  desktop host:** 213 checks, 0 failures; `test_pci` 156 with the bridges now above its
  card. Three planted bugs, caught (§3.18.3, step 4, as built); only those rows ran.

  *Not run:* anything on RenkuOS or a card; a chain deeper than 32; a missing parent
  (it reads as a root bus, as built); `pci_ignore_hotplug`, `pcie_get_mps` and
  `pci_get_subsys` (Linux's, unchanged, and not on M1's paths).
- **ACPI** (§3.18.4, step 1), `tests/host/test_acpi.c`, with `fake_acpi.c` as RenkuOS's
  side (results built in a block of its own, as ACPICA lays one out) and the fake PCI
  module: an allocated package of a string, a buffer and an integer comes back as the
  layer's `kmalloc` copy, its pointers moved, `kfree`-able, ACPICA's block freed; a
  pointer outside the block, a buffer past its end and a package holding itself each
  refused, ACPICA's block still freed and nothing left; a failure's block freed;
  `ACPI_ALLOCATE_LOCAL_BUFFER` refused unevaluated; the caller's own buffer passed through;
  `acpi_evaluate_integer`, and `AE_BAD_DATA` for a string; a full path in a `kmalloc` copy
  with its length; a table found and not found; `register_acpi_notifier`'s pair, a second
  unregister `-ENOENT`, and the blocking chain called, `NOTIFY_BAD` returned, not called
  once off; `acpi_dev_get_first_match_dev` found and put, a `_UID` refused with a warning;
  the companion: the `_ADR`s from the root port down (`0x10001`, 0, 0, 0), its handle set
  before `device_add`, freed at release; none, two children with one address and two roots
  give none, with their messages; no search with `acpi_disabled`; add, bind, unbind and
  remove, the card present before it is bound and after it is unbound. **Result,
  2026-12-08, on the desktop host:** 95 checks, 0 failures. One planted bug, caught (a
  result's pointers not bounded by its block); only that row ran. With the card now added
  before it is bound, `test_pci` 158, `test_pci_state` 213, `test_irq` 143, `test_layer`
  796 and `test_ktest` 1,400 checks, 0 failures; all 28 host tests pass.

  *Not run:* `renku/acpi.cpp`'s search of the device manager (RenkuOS code; it runs with the
  layer test on a machine); anything on RenkuOS or a card; a firmware's real tables.
- **The layer's start and stop** (§4.4), `tests/host/test_layer.c`, with fakes of the
  firmware loader and the PCI module and an empty module table: two start and stop cycles,
  each silent and with nothing left (heap, areas, modules taken, threads unjoined, no
  "still allocated", "left at exit" or "still inside" line); a second start and a stop
  when stopped each warn and are refused; a missing firmware loader or PCI module fails
  start with nothing left; each heap allocation of start failed in turn (more than 50),
  each undone with nothing left. **Result, 2026-12-07, on the desktop host:** 796 checks,
  0 failures, run twice. One planted bug, caught (start's unwind missing the work queues'
  exit); only that row ran.
- **The layer test's checks on the host** (§4.4), `tests/host/test_ktest.c`: the kernel
  checks of `tests/renkuos/layer_ktest.c` (1 to 6 and 8) run with the layer started, a
  harness thread standing in for the RenkuOS timer (interrupts off, the interrupt mark
  on), and an unknown check refused (`-EINVAL`). **Result, 2026-12-07, on the desktop
  host:** 1,400 checks, 0 failures, three runs. *Not run on the host:* 7 (a program's
  signal) and 9 (M0's module), which need RenkuOS. The checks on RenkuOS are the machine
  run (§4.4).
- **The section check** (§3.11), `tests/sections/run.sh`, with the host's gcc: a clean
  object passes; an object with each of 13 refused sections, a constructor, a file that
  isn't ELF, and a truncated one are refused. **Result, 2026-12-05:** 17 passed, 0 failed.
  Caught: a row taken out of the list, and prefix matching turned off.

## 10. Parts, and what the person decides

**Parts** (a choice of this design):

1. **Build.** The layer's headers and functions, until the ported files compile and the
   add-on links with no unresolved symbol beyond RenkuOS's kernel. This part designs what
   is marked *to design in part 1* above, in this note, before the code. Nothing runs.
2. **The layer alone, on the test machine** (§4.4; moved ahead of the rest of part 1 by the
   person, 2026-12-07). A test driver exercising locks, waits, timers,
   work queues, memory and pages, without the GPU. The VM is never used for kernel add-ons.
   **Done 2026-12-07:** three runs on the RX 9060 XT machine, every check passed (§4.4).
3. **Stages A to D on the card,** one run each, each with the person's yes.
4. **Stage E, the gate,** three runs.

**Decided by the person, 2026-12-04** ("yes 4 reboots is fine continue"):

- **The staged runs** (§6.1): four runs, stages A to D, each with a reboot and asked for
  first, then the gate. Agreed in so many words.
- **The layer's base:** Linux 7.3's files unchanged, on a layer written here (§3.1). The
  person said to continue after the recommendation without naming it, so it is taken as
  agreed and can still be changed. The alternative was OpenBSD's own patched copy of the
  DRM tree, which follows a Linux release that isn't recorded (R3 §4).
- **Where the package's source lives:** likewise taken from the recommendation. It is a
  local dev tree beside the RenkuOS one, `amdgpu-linux-7.3` in the dev-tree folder (the
  place agreed for M0, M0 §11). It becomes a repository when the person creates one and
  pushes it.

**For the person to confirm** (not blocking): the layer zeroes every allocation (§3.13),
as Linux does with `init_on_alloc`, which is off in Linux's build.

**For the person to decide, later** (not blocking): `CONFIG_LIST_HARDENED` is off, as in
Linux's build (§3.12). On, each list change checks its neighbours' pointers first and
reports corruption instead of following it (`include/linux/list.h:57-143`), with
`lib/list_debug.c`. Recommended on, with `FORTIFY_SOURCE` below. `CONFIG_FORTIFY_SOURCE` is off, as
in Linux's build (§3.10). On, it adds compile-time and run-time bounds checks to `memcpy`
and the other string functions (`include/linux/fortify-string.h:17-19`), and the layer must
provide `__fortify_panic`. Recommended on, once the build links; it is a hardening beyond
Linux's own build.

**For the person to decide, before M2** (not blocking M1): whether the layer's workqueue
pools get a cap on their workers (§3.16.3). Linux bounds them only by each queue's
`max_active` (1024 or 2048 for the system queues) and memory. RenkuOS allows 4096 threads in
the whole system (`thread.cpp:85`). From M2, a program could make many work items block at
once and push the worker count towards that limit. A cap protects the system's thread limit
but can deadlock work items that wait on each other, which Linux allows. No ioctl reaches
this in M1.

## 11. Not verified

- amdgpu starting with blocks masked (§6.1).
- What controls the fans between the SMU firmware's load and the SMU's start (§6.2).
- What the screen shows before stage D (§6.3).
- Whether the card comes back cleanly after a reboot without amdgpu's shutdown hook (§4.2).
- Whether each configuration option turned off in §2 leaves amdgpu what it needs.
- OpenBSD's `dma_fence` against Linux 7.3's, call by call (§3.3).
- The layer's `ww_mutex` under contention (§3.7). Its rules are read from Linux, but none
  has run.
- The rename by assembler label (§3.6, §3.9) with RenkuOS's GCC 13.3. It was tried with the
  host's GCC 14.2 only: a label on the first declaration is kept by a later one without
  it.
- Who can read the syslog on RenkuOS, which decides what a printed address gives away
  (§3.10).
- Whether the AMD test machine has a serial port, which decides what each message costs
  (§3.10).
- Where the add-on's image bounds come from, for `%ps` (§3.10, *to check at link*).
- What RenkuOS's add-on link does with sections the check doesn't refuse, and whether the
  linked add-on has any section the check refuses on objects (§3.11, *to check at link*).
- Whether every CPU RenkuOS supports has `popcnt` (§3.11). Not assumed.
- The atomic reserve's class sizes and counts, and the cache line size of 64 that
  `SLAB_HWCACHE_ALIGN` uses (§3.13): to be measured and read at bring-up.
- An atomic insertion into a block-table shard past seven eighths (§3.13): out of the
  host test's reach.
- `layer/src/renku/memory.cpp` (§3.13): a host syntax check only, not a RenkuOS build.
- How long RenkuOS's run allocator can wait for pages when memory is short (§3.14): its
  reservation waits (`vm_page.cpp:3064`), so Linux's `__GFP_NORETRY`, fail at once, isn't
  kept exactly. Read, not run.
- How many syslog lines TTM's failed large blocks write on a used machine (§3.14): to be
  counted at bring-up.
- How RenkuOS copes with thousands of kernel areas, one per block (§3.14), when memory is
  fragmented and TTM falls back to small blocks. A scatter table adds one area for each 127
  entries. Read, not run.
- That no ported code appends to a scatter table that has entries, which the layer refuses
  (§3.14). Read from the code, not run.
- Whether the TSC that `system_time_nsecs()` reads agrees across CPUs on the test machines
  (§3.15). `jiffies` and `ktime` read it on whichever CPU the caller runs, so they are
  monotonic across CPUs only if it does. Linux checks this at boot. RenkuOS sets every
  TSC to 0 together at boot (`arch/x86/arch_cpu.cpp:1432-1451`, read 2026-12-07).
  *Measured 2026-12-07 on the RX 9060 XT test machine (§4.4):* `ktime_get` written on one
  CPU and read on another never went back, in 17 to 20 million samples per run, in four
  runs. That is one machine, one boot, and about half a second per run; the NVIDIA
  machine is still to measure.
- Whether RenkuOS suspends, which would make boot time differ from monotonic time
  (§3.15). Not read; they are the same in the layer.
- `layer/src/renku/time.cpp` (§3.15): a host syntax check only, not a RenkuOS build.
- The functions that warn and fail until M3 (§3.14): shmem, folios,
  `vmf_insert_pfn_prot`, `vm_get_page_prot`, `mark_page_accessed`,
  `set_page_dirty`, `__folio_put`, `check_move_unevictable_folios`, `split_page`.
  That amdgpu reaches none of them in M1 is read from the code, not run.
- **What Linux's exec does to `mm` and the tgid** (§3.16.1): it is in `fs/exec.c`, which
  is outside the clone's sparse checkout. To read before M2 (the master check compares the
  tgid's pid object) and M3 (userptr compares `mm`).
- **RenkuOS's thread notices swap team and thread** in `THREAD_REMOVED` and `THREAD_ADDED`:
  the two-argument `Notify` passes them in the wrong order (`renkuos-source/src/system/kernel/thread.cpp:142-145`,
  against `:127`). Read, not run; the design doesn't use them. To raise with RenkuOS.
- **That every place RenkuOS calls the layer goes through `renku_enter`** (§3.16.1) is
  checked by the warning outside an entry, at run time. A path never run is not checked.
- **How long DC's floating-point sections keep preemption off on RenkuOS** (§3.16.2): Linux
  runs them so too, but their length on this card is to be measured on the hardware.
- **That the scheduler's log line for a thread blocking with preemption disabled**
  (`scheduler.cpp:522-530`) **never appears** in a driver run is to be read from the syslog
  on the hardware; the layer's own check should make it impossible.
- **Joining by thread id** (§3.16.3): `wait_for_thread` finds a thread by id, and ids wrap
  (§3.16.1). A layer thread joined long after it ended could, after a wrap, name another
  thread. RenkuOS's own compat code relies on the same call (`callout.cpp:157`,
  `taskqueue.c`). Read, not run.
- **The timer thread's and the vblank workers' real-time priorities on the hardware**
  (§3.16.3): chosen from RenkuOS's own threads of the same kind. Their effect on the
  desktop's latency is to be seen at bring-up.
- **How soon a woken layer thread runs** (§3.16.3): the reschedule after a wake is read
  from RenkuOS's scheduler, not measured.
- **How far RenkuOS's µs and ns clocks drift apart** (§3.16.3, as built): two separately
  rounded factors over one TSC, read from the source, not measured. The timer thread's
  relative wait doesn't depend on it; anything that mixes an absolute µs deadline with the
  ns clock would.
- **The layer's thread calls on RenkuOS** (§3.16.3): `layer/src/renku/thread.cpp` passed
  the host syntax check only. Spawning, resuming, joining, priorities and the reschedule
  are tested on the harness's pthreads.
- **A callback that blocks anyway** (§3.16.3): the layer busy-waits a callback's sleeps,
  but RenkuOS code it calls could still block (a mutex). RenkuOS then switches the thread
  out with preemption disabled (`scheduler.cpp:522-530`), and another thread on that CPU
  would read the callback mark as its own (`in_interrupt` true). That is a driver bug Linux
  would report too; the layer doesn't detect it.
- **The sections and RCU on RenkuOS** (§3.16.4): that a thread with interrupts or
  preemption disabled stays on its CPU, so `smp_get_current_cpu` names the CPU counted in
  on, is read from RenkuOS (`thread_types.h:429-432`, `scheduler.cpp:517-530`), not run.
  The host harness models it. `renku_cpu_count` in `layer/src/renku/log.cpp` passed the
  host syntax check only.
- **The cost of counting sections** (§3.16.4, as built): two fully ordered atomics per
  section, plus a short slot scan for `preempt_disable`. To measure on the hardware; the
  host's only timed test can't tell it from load.
- **Memory ordering** (§3.16.4): the host tests ran on x86-64, as RenkuOS's target is, and
  x86's ordering hides a missing barrier the compiler doesn't move. No row plants a
  missing or weakened barrier, and none could be caught there; the barriers are read
  from Linux's (`tree.c:820-835`, `context_tracking_state.h:101-105`,
  `srcutree.c:771-790`).
- **Four rules no planted bug tests** (§3.16.4), each a race the host can't make happen
  on demand. Read, not tested:
  - the snapshot's order, `exits` before `depth` (the other order only waits longer);
  - SRCU's wait on the inactive index before the flip, which matters for a reader that
    read the index before an earlier flip and counted after it;
  - `rcu_barrier` at exit, whose absence the RCU thread usually hides by running the last
    list before it stops;
  - the depth repair's move of `exits`: a grace period has to read the −1 in the moment
    before the repair.
- **The stall warning** (§3.16.4) after 21 s is not run by the host tests.
- **Boot time equal to monotonic time** (§3.16.3, step 2): the hrtimers keep one queue for
  `CLOCK_MONOTONIC` and `CLOCK_BOOTTIME` because the layer reads no suspend (`clock.c`).
  If RenkuOS's suspend comes to the layer, `CLOCK_BOOTTIME` timers need their own queue.
- **Hrtimer lateness on RenkuOS** (§3.16.3, step 2): the thread waits in whole µs and
  wakes when RenkuOS runs it; how late a vblank timer fires is to be seen on the hardware.
- **A workqueue rescuer running work** (§3.16.3, step 2): made and joined in the test, but
  never run, as worker creation never failed there.
- **`rwlock_t` writer starvation** (§3.16.5): RenkuOS's `rw_spinlock` has no writer
  priority (`smp.cpp:390`, `:470`), and a writer that waits 100,000,000 turns panics
  (`smp.cpp:68`, `:391`). Whether `drm_vma_manager`'s readers, under mmap load, ever keep
  a writer out that long is to be measured in M2.
- **The layer's `rw_spinlock` calls** (§3.16.5): `lock.cpp`'s `renku_rw_lock`,
  `renku_rw_unlock` and `renku_rw_trylock` passed the syntax check and the VM build; the
  host tests run them on a model. Not run on RenkuOS, nor under `KDEBUG_LEVEL_2`, where a
  read lock with interrupts on panics (`smp.cpp:467-471`).
- **`GCC_VERSION`** (§3.16.5) is fixed at 130300, RenkuOS's GCC 13.3. If RenkuOS's
  compiler changes, the row has to follow; nothing checks it yet.
- **A block marked short** (§3.16.5): `check-linux-blocks.py` compares the lines a block
  names, so a block that ends a line early passes it. Twice now the compiler caught it.
- **The per-CPU section on RenkuOS** (§3.17): that RenkuOS's loader relocates the
  section's bounds in the add-on, and that the copies work there. The VM's link is the
  only check so far (§7).
- **The atomic reserve and handles** (§3.17): how far a program making handles in a loop
  lowers the reserve that interrupt-time allocations share; to measure at bring-up.
- **`lib/find_bit.c` and `lib/bitmap.c`** (§3.17) are in as blocks only; the whole files
  wait for `random.h` and `device.h`.
- **Firmware's `-EIO`** (§3.18.1): Linux's codes for a file that isn't regular, is empty,
  too large or short to read come from `fs/kernel_read_file.c`, outside the sparse clone.
  No ported caller tests them: amdgpu gives every failure as `-ENODEV`.
- **The module table on real modules** (§3.18.1): `gen-modules.py` has run only on the test's
  fake modules and on the layer alone (0 modules). It meets real ones as their files compile.
- **Uevents** (§3.18.1) are logged, not delivered. DRM's hotplug event reaches app_server
  another way, which M2 designs.
- **I2C on hardware** (§3.18.2): the core has run only against fake adapters on the host.
  amdgpu's display and SMU buses, their quirks and timeouts, and an EDID read through
  them are first exercised at bring-up.
- **Priority inversion on the bus lock** (§3.18.2): RenkuOS's mutex lends no priority; how
  long a display or SMU transfer can hold a waiter back is not measured.
- **`system_state` at shutdown** (§3.18.2) stays `SYSTEM_RUNNING` until the reboot hook
  (§4.2) exists, so the I2C core's atomic transfers are never used.
- **No call trace** (§3.18.1): `dump_stack` names its caller only. RenkuOS's
  `arch_get_stack_trace` could give a trace, but it is the kernel's private interface;
  using it from an add-on would be a decision of its own.
- **PCI on hardware** (§3.18.3, step 1): the core has run only against a fake module on
  the host, and the RenkuOS side (`pci.cpp`, `renku_map_physical`) has only compiled
  (the host syntax check, the VM build). The BARs this card reports through `pci_info`
  (which are 64-bit, their sizes, the ROM), the reservation against the running system,
  and config reads through the real module are first seen at bring-up, and recorded from
  `listdev` and the syslog.
- **Memory types on hardware** (§3.18.3): `ioremap`'s strong UC uses PAT entry 3 as the
  firmware left it, and a mapping whose type conflicts with one the range already has
  fails (`vm.cpp:2326-2340`). Neither has been seen on a machine: which type another
  mapping of the card's BARs already holds when the layer binds is to be read at
  bring-up.
- ~~**`is_vmalloc_addr`** answering only for a start~~: fixed in step 3 (§3.18.3), with the
  range table.
- **DMA on hardware** (§3.18.3, step 3): the mapping rules have run against the host's fake
  RAM only. Whether RenkuOS gives physically aligned blocks below 4 GiB on a real machine,
  and whether amdgpu's 44-bit mask and the card agree, is seen at stage A.
- **`dma_map_resource`** (§3.18.3, step 3) checks the mask only, as Linux 7.3. Its callers
  map amdgpu's own VRAM aperture for another device's import (M3). Whether to hold its
  range to a BAR of a device the layer made, as `ioremap` is, is M3's to decide.
- **`struct page` has no `mapping`.** `amdgpu_gart.c:138-139` sets it on the GART table's
  pages; the layer's `struct page` has `private`, `lru` and its block (§3.14). That file
  doesn't compile yet (the census, §7); the field is added, or the use reviewed, when it
  does. Read 2026-12-07.
- **PCI step 4 on hardware** (§3.18.3, step 4): the topology, saved state, the ROM and the
  link have run only against the host's fake. Read at stage A, from the bind's log and
  amdgpu's: the chain RenkuOS's bus numbers give on this machine (root port, `1002:1478`,
  `1002:1479`, the card on bus 45); BAR 0's size under RenkuOS (Linux saw 16,384 MiB,
  R3 §1.4); whether the ROM BAR holds an image like VFCT's, and its size; the link
  amdgpu reads and passes to the SMU.
- **MSI after a reset** (§3.18.3, step 4, item 5): after a reset with MSI on, the card's
  MSI registers are lost and the layer can't write them back; `pci_restore_msi_state`
  warns and amdgpu's interrupts stop. Only recovery and a reset in a running driver get
  there, both outside M1 (§1); `gpu_recovery` is the person's to decide (§3.18.3,
  *Open*). A call to the bus manager that writes a configured MSI again would be needed.
- **A missing parent bridge** (§3.18.3, step 4, as built) reads as a second root bus,
  without a warning. Not seen on x86 machines, whose root buses RenkuOS numbers from the
  firmware's.
- **Bridges stay mastering** (§3.18.3, as built): RenkuOS turns mastering on in every
  bridge above the card and never clears it. The layer clears the card's own bit, which
  is what lets it write memory.
- **Interrupts on hardware** (§3.18.3, step 2): the handler path has run only against
  fakes on the host, and the RenkuOS side (`configure_msi`, `enable_msi`,
  `install_io_interrupt_handler`) has only compiled. Whether this card gets its MSI vector,
  that the vector reaches the handler, and that `RPTR_REARM` with the layer's replay loses
  no interrupt are first seen at bring-up. INTx is not to be tested on this card unless
  MSI fails; a shared INTx line with `B_NO_HANDLED_INFO` is not seen on a machine.
- **A card with MSI-X only** (§3.18.3, step 2) gets INTx, where Linux would give it MSI-X;
  none is at hand. *To revisit with such a card.*
- **An interrupt storm** (§3.18.3, step 2): a card that interrupts without pause is
  bounded only by amdgpu's per-pass limit; RenkuOS turns off a mostly unhandled vector only
  in a `DEBUG_INTERRUPTS` build. Not seen; not tested.
- **ACPI on the AMD test machine** (§3.18.4 step 1). *Read 2026-12-08* on the RX 9060 XT
  machine (hrev60072+1826), without loading amdgpu: `/dev/acpi/namespace`
  (`bus_managers/acpi/Module.cpp:294`, 2,876 lines) and `listdev -d`, which prints each
  device manager node's attributes (`src/bin/listdev/listdev.cpp:83-141`):
  - one PCI root, `\_SB_.PCI0`, `_HID` `PNP0A08`, `_CID` `PNP0A03`;
  - the card's chain on RenkuOS's PCI bus: root port 00:03.1 (1022:1483), the switch's
    upstream port on bus 43 (1002:1478), its downstream port on bus 44 (1002:1479), the
    card 45:00.0 (1002:7590), so the layer's addresses are {0x30001, 0, 0, 0};
  - in ACPI: `GPP8` (`_ADR` 0x30001) → `SWUS` (0) → `SWDS` (0) → `VGA_` (0), and `HDAU`
    (1) beside the card. `GPP8` also has a child `D00A`, with `_ADR` 0xff, as each `GPPx`
    port has a `D00x`: it doesn't match. Walked over the read attributes, the search finds
    one node per level, `\_SB_.PCI0.GPP8.SWUS.SWDS.VGA_`, so the card gets a companion;
  - under `VGA_`: ATIF (with `AF00`-`AF16`) and ATPX; no ATRM, no ATCS and no `_ROM`
    anywhere in the namespace. Linux took the VBIOS from VFCT (R3 §1.4), a table, which the
    dump doesn't list; whether RenkuOS's `get_table` finds it is first seen at bring-up.

  The raw readings are kept locally (captures). The search itself has not run on the
  machine (below).
- **ACPI events reach no one** (§3.18.4 step 1): nothing on RenkuOS calls the layer's ACPI
  notifier, so ATIF's firmware requests (laptops: brightness, display switching) and
  power-source changes don't reach amdgpu. *To revisit with a laptop.*
- **Machines with several PCI roots** (§3.18.4 step 1) give the card no companion: telling
  the roots apart needs their bus ranges, not read. None is at hand.
- **The device manager's search for the companion** (§3.18.4 step 1, as built),
  `renku/acpi.cpp`, has compiled and linked on RenkuOS but has not run: the host tests set
  its result. It first runs on the AMD machine, with the layer test or amdgpu, where the
  syslog says whether the card got a companion.

## Licences of the sources drawn on

- **Linux amdgpu, DRM, TTM, the scheduler:** as each file says; amdgpu's is the MIT
  permission notice (R3, licences). The DRM core is mixed. Of the 128 `.c` files in
  `linux-7.3`'s `drivers/gpu/drm`, `display`, `ttm` and `scheduler` (the clone's sparse
  checkout):
  - 87 are MIT, or GPL-2.0 or MIT;
  - 21 are GPL-2.0 only or GPL-2.0-or-later;
  - 19 have no notice in their first 30 lines. Each one's licence is read in part 1.

  So the add-on as a whole carries GPL-2.0 code. RenkuOS's rule D3 allows that only as a
  loadable add-on in a package of its own (R4 §10), which is this design (ARCHITECTURE.md
  §9). The layer's own code is MIT and goes in that package.
- **Linux's shared code used:** `dma-resv.c`, `buddy.c`, `aperture.c` MIT; `hdmi.c` its MIT
  permission notice (R3 §8.5); `lib/refcount.c` GPL-2.0 (§3.8); `lib/ctype.c`,
  `lib/errname.c`, `lib/hexdump.c` and `lib/hweight.c` GPL-2.0 (§3.10, §3.11); and
  `lib/vsprintf.c` and `lib/string_helpers.c` GPL-2.0-only, the formatter adapted from them
  (§3.10).
  `kernel/sched/wait.c` GPL-2.0-only, `kernel/sched/swait.c` and `completion.c` GPL-2.0, as
  marked blocks (§3.16.2).
  `kernel/locking/rwsem.c` GPL-2.0, as marked blocks; `lib/ratelimit.c` GPL-2.0-only,
  unchanged; and as marked blocks, `kernel/sched/core.c`'s wake queue and
  `kernel/printk/printk.c`'s `__printk_ratelimit`, both GPL-2.0-only (§3.16.5).
  `lib/xarray.c` GPL-2.0+, `lib/idr.c` GPL-2.0-only, `lib/radix-tree.c`
  GPL-2.0-or-later, unchanged; `lib/find_bit.c` GPL-2.0-or-later and `lib/bitmap.c`
  GPL-2.0-only, as marked blocks; the marked lines of `kgdb.h`, `smp.h`, `irqflags.h` and
  `sched/mm.h`, GPL-2.0 (§3.12, §3.17).
  `lib/kobject.c`, `lib/kobject_uevent.c`, `drivers/base/core.c`, `class.c`, `devres.c`,
  `base.h` and `power/power.h` GPL-2.0, as marked blocks; `kernel/module/main.c`
  GPL-2.0-or-later, as marked blocks; `lib/kasprintf.c` GPL-2.0, unchanged; the marked
  lines of `module.h` (GPL-2.0-only), `moduleparam.h`, `numa.h` and `energy_model.h`
  (GPL-2.0); `lib/string_helpers.c`'s `strreplace` with that file's other blocks (§3.18).
  The layer's `firmware.c`, `firmware.cpp`, `asm/device.h`, `asm/sections.h` and
  `tools/gen-modules.py` are MIT.
  `drivers/i2c/i2c-core-base.c`, `i2c-core.h` and `i2c-boardinfo.c` GPL-2.0-or-later, as
  marked blocks; `drivers/i2c/algos/i2c-algo-bit.c` GPL-2.0+, unchanged (§3.18.2). The
  layer's `main.c`, `rtmutex.h`, `acpi.h` and `regulator/consumer.h` are MIT; `acpi.h`
  holds ACPICA's `acpi_handle` typedef (`include/acpi/actypes.h`, dual BSD-3-Clause or
  GPL-2.0 as its header says), one line.
  `drivers/pci/pci.c`, `pci.h`, `access.c`, `probe.c`, `pci-driver.c` and `irq.c`
  GPL-2.0, as marked blocks, and the layer's `pci_enable_resources` adapted from
  `setup-res.c` (GPL-2.0); `arch/x86/lib/iomem.c`, which has no notice and so is under
  Linux's `COPYING` (GPL-2.0 only, `COPYING:1-8`), as a marked block; the marked lines of
  x86's `asm/io.h`, `asm/pgtable_types.h`, `asm/page_types.h` and of `mm.h` (GPL-2.0) and
  of `asm-generic/io.h` (GPL-2.0-or-later); `asm-generic/pci_iomap.h` GPL-2.0+,
  `cc_platform.h` and `bitfield.h` GPL-2.0-only, unchanged (§3.18.3). The layer's
  `pci.c` and `io.c`, `asm/page.h` and `asm/pgtable_types.h` are MIT AND GPL-2.0, its
  `asm/io.h` MIT AND GPL-2.0 AND GPL-2.0-or-later; `pci.cpp` and `renku_map_physical` are
  MIT.
  For step 2, `drivers/pci/msi/api.c` and `pcidev_msi.c` GPL-2.0, as marked blocks in
  `pci.c`, which carries `api.c`'s credits; the marked lines of `interrupt.h` and
  `hardirq.h` (GPL-2.0), so the layer's `interrupt.h` is MIT AND GPL-2.0. The layer's
  `irq.c`, `fake_pci.c` and `test_irq.c` are MIT.
  For step 3, `dma.c` and `vmrange.c` are new and MIT: written from Linux's rules and
  citing them, with no line copied; `test_dma.c` is MIT.
  For step 4, `drivers/pci/rom.c`, `rebar.c`, `search.c`, `vc.c`, `pcie/aspm.c` and more of
  `pci.c`, `probe.c`, `access.c` and `pci.h` GPL-2.0, as marked blocks in the new
  `pci_internal.h`, `pci_state.c` and `pci_rom.c`, which are MIT AND GPL-2.0 and carry
  those files' credits (`vc.c`'s Red Hat and Alex Williamson; `aspm.c`'s Intel, Zhang
  Yanmin and Shaohua Li; `rom.c`'s Jon Smirl and Silicon Graphics; `search.c`'s Greg
  Kroah-Hartman); the layer's `pcibios_resource_to_bus` follows `host-bridge.c`
  (GPL-2.0) without copying it. `test_pci_state.c` is MIT.
  For §4.4, `start.c`, `tests/renkuos/` (the driver, the checks in the kernel, the probe
  and their header), `test_layer.c`, `test_ktest.c` and `tools/run-layer-test.sh` are new
  and MIT.
- **OpenBSD:** `drm_linux.c` ISC; its headers public domain, ISC or MIT as each says.
- **linux-firmware's amdgpu files:** `LICENSE.amdgpu`, binary redistribution (R3 §2.3).
- **RenkuOS:** MIT.
