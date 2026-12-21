# Architecture: hardware Vulkan on RenkuOS

**Status: proposal, 2026-12-04. Nothing here is decided.** This document sets out the options
for each design decision, the evidence for and against each, and a recommendation. A person
makes each decision and records it in §12. Driver work starts after that.

The evidence is in the research notes, [R1](research/R1-nvk-radv-kernel-interface.md) to
[R6](research/R6-presenting.md). They cite every fact as `path:line` in the clones pinned in
[SOURCES.md](SOURCES.md). This document cites the notes by section. The few facts it adds are
cited the same way, and were read for it on 2026-12-04. Nothing has run on a GPU under
RenkuOS yet. Everything below is from reading source, plus one build of NVIDIA's RM on Linux
(R2 §1.2), one build of Linux 7.3's amdgpu (R3 §8), and readings of the RX 9060 XT under
Linux (R3 §1.3–1.4).

## 0. The recommendation in short

| # | Decision | Recommended | Main alternative |
|---|---|---|---|
| 1 | AMD kernel driver | **Linux's amdgpu on a compatibility layer** (K1), with its display code, in its own package. Probe P1 found the layer bounded (R3 §8). | A native RenkuOS driver, extending idumych's render node with new hardware code for each GPU generation (K2) |
| 2 | How RADV reaches it | **Linux's amdgpu interface, through a RenkuOS port of libdrm** (U1). RADV is unchanged. | A RenkuOS `ac_drm_*` back end in Mesa, like idumych's (U2) |
| 3 | NVIDIA | **NVIDIA's open RM in its own package, with a new NVK `nvkmd` back end** (K2 with U2). This was already the preferred option. | A GSP client of our own (K3) |
| 4 | Shared kernel core | **A `generic/gpu` kernel module:** timeline sync objects, the device-node convention, firmware loading, mapping into teams, area import | Each driver keeps its own |
| 5 | Sync objects | **Kernel timeline sync objects with Linux's `drm_syncobj` semantics, written fresh or from MIT and ISC sources** | Mesa's emulated timelines |
| 6 | Presenting | **Mesa's buffer copy with R6's fixes first, then zero-copy into app_server (Z1); OpenGL through radeonsi on AMD (the person's choice of 2026-12-14, M5 note §5) and through zink's Vulkan swapchain path on NVIDIA** | Exporting the driver's own mappings to app_server (Z2) |
| 7 | idumych's and atomozero's drivers | **radeon_hd keeps GFX8 and the older cards' display. pvr moves to the shared sync objects and area import, and gets the surface.** | Shape the new design to fit their current interfaces |
| 8 | Display | **The GPU drivers drive the screen from the start: modes and refresh rates, several monitors with hotplug, vsync, frames scanned out from GPU memory. Corrected (R8 §10): implement the RenkuOS team's proposed accelerant head API (`renkuos-planandgovernance/multi-monitor-design.md`) in a KMS accelerant for amdgpu and an NVKMS accelerant for NVIDIA (8a), and propose the hooks GPU scanout needs as additions to it.** Chosen 2026-12-04. Several monitors are designed in but switched on only once RenkuOS has the head API. | app_server speaks KMS itself (R8's first recommendation); a display interface per driver |

**Why, in short:** the project has to carry every recent card. Only K1 gets AMD there
without writing new hardware code for each GPU generation. FreeBSD and OpenBSD run amdgpu this
way, each with a compatibility layer and a few hundred changed lines inside amdgpu (§2.2).
Display makes the case stronger: amdgpu's display code is 686,582 lines in Linux 7.3, and
writing it again for each display generation isn't realistic (§8). NVIDIA is the opposite
case. Its kernel code is already OS-independent, and Linux's nouveau is ruled out (§4).

## 1. What is fixed already

These are not open. They come from the project's goal, or from the user's earlier
directions, and the options below assume them.

- **Mesa's own Vulkan drivers, changed as little as possible:** RADV for AMD, and NVK for
  NVIDIA GPUs with a GSP. OpenGL is radeonsi on AMD, as on Linux, and Zink on NVK for
  NVIDIA (corrected 2026-12-14, M5 note §5).
- **Presenting through `VK_RENKU_surface`,** the swapchain lavapipe uses today. Wine's Vulkan,
  DXVK and vkd3d-proton then need no changes of their own.
- **Display is part of the goal, not a later step** (the user's direction, 2026-12-04). The
  GPU drivers drive the screen:
  - every resolution and refresh rate the monitor offers;
  - several monitors, and monitors plugged in or out while running;
  - vsync, so frames don't tear;
  - frames shown straight from GPU memory, without app_server's CPU copy.

  The firmware's framebuffer (VESA or the framebuffer driver) is only the fallback, and the
  way the machine is reached while a driver is brought up.
- **Every recent card, not only the two test cards** (an RX 9060 XT, 1002:7590, and an
  RTX 4060, 10de:2882). Where idumych's or atomozero's interface is weaker for that, the
  better design is chosen, and the change to their driver is part of the plan.
- **No nouveau.** Neither Linux's nouveau kernel driver nor its interface is used for NVIDIA.
- **Firmware is the vendors' binaries on every route:**
  - AMD's files are in linux-firmware, and their licence allows redistribution on any
    operating system (R3 §2.3).
  - NVIDIA's GSP files come from NVIDIA's driver package, at the RM's exact version
    (R2 §4).
- **RenkuOS's licence rule (D3)** (R4 §10):
  - new kernel code is MIT, BSD or ISC;
  - anything else needs a council decision;
  - copyleft code may only land as a loadable add-on in its own package.

## 2. Decision 1: the AMD kernel driver

### 2.1 The options

- **K1: Linux's amdgpu on a compatibility layer.** amdgpu is taken almost unchanged, with
  Linux's DRM core parts it uses: GEM, `drm_syncobj`, the scheduler, TTM and the buddy
  allocator. Underneath, a layer maps Linux's kernel API onto RenkuOS's. FreeBSD's drm-kmod
  does this over LinuxKPI, and OpenBSD over its own smaller layer.
- **K2: a native RenkuOS driver,** in the shape of idumych's radeon_hd render node. The
  hardware code for each GPU generation is written for RenkuOS, from amdgpu's MIT sources.
- **K3, a native bring-up of the firmware engines,** amounts to K2 for AMD. The PSP, SMU, MES
  and the other engines are started by code written for RenkuOS. It isn't treated
  separately here.

### 2.2 Evidence

**What any route must do on an RDNA 4 card** (R3 §2.2):

- the PSP loads the firmware;
- the SMU must be up;
- MES maps even the kernel's own queues.

So before the first submission, either route must bring up these blocks: common (soc24),
GMC 12, IH 7, PSP 14, SMU 14, GFX 12 with IMU, SDMA 7 and MES 12. No route gives an early
shortcut on this card.

**The cost of each new generation in K2.** These are line counts, with `wc -l`, of the main
block files in `linux-7.3/drivers/gpu/drm/amd/amdgpu/`, read for this document. A native
driver would have to express each set again:

| Generation | Files counted | Lines |
|---|---|---|
| Vega (GFX9) | `gfx_v9_0`, `gmc_v9_0`, `sdma_v4_0`, `vega10_ih`, `psp_v3_1`, `soc15`, `gfxhub_v1_0`, `mmhub_v1_0` | 16,917 |
| RDNA 1 and 2 (GFX10) | `gfx_v10_0`, `gmc_v10_0`, `sdma_v5_0`, `sdma_v5_2`, `navi10_ih`, `psp_v11_0`, `nv`, `gfxhub_v2_0`, `_v2_1`, `mmhub_v2_0`, `_v2_3` | 20,515 |
| RDNA 3 (GFX11) | `gfx_v11_0`, `gmc_v11_0`, `sdma_v6_0`, `ih_v6_0`, `ih_v6_1`, `psp_v13_0`, `mes_v11_0`, `imu_v11_0`, `soc21`, `gfxhub_v3_0`, `mmhub_v3_0` | 17,737 |
| RDNA 4 (GFX12) | `gfx_v12_0`, `gmc_v12_0`, `sdma_v7_0`, `ih_v7_0`, `psp_v14_0`, `mes_v12_0`, `imu_v12_0`, `soc24`, `gfxhub_v12_0`, `mmhub_v4_1_0` | 14,565 |
| Power management, per SMU generation | `pm/swsmu/smu11/*.c`, `smu13/*.c`, `smu14/*.c` | 13,828; 18,655; 6,745 |
| Shared by all | `amdgpu_*.c` (111 files); `pm/swsmu/amdgpu_smu.c`, `smu_cmn.c` | 109,481; 5,907 |

- **These are the main files, not complete lists.** Each generation also has smaller files
  (NBIO, HDP, the other hubs and the RLC helpers). R3 §2.2's 29,000 lines for RDNA 4 count
  the common PSP and SMU code too.
- **K2 doesn't need all of `amdgpu_*.c`.** It does need its own versions of a part of it:
  rings, interrupts, GPU VM, firmware headers, the PSP's common code. How large a part has
  not been measured.

**What K1 costs, from the two systems that do it:**

- **The layer:**
  - FreeBSD's LinuxKPI is 70,855 lines, plus 2,773 in drm-kmod;
  - OpenBSD's layer is 4,186 lines of C and 64,437 lines of headers (R3 §3, §4).
- **Inside amdgpu, both change little:**
  - FreeBSD: 54 `__FreeBSD__` lines in 28 files under `amd`;
  - OpenBSD: about 300 marked lines (R3 §3, §4).
- **They keep up with Linux to different degrees:**
  - OpenBSD's amdgpu reports interface 3.64, the same as Linux 7.3;
  - drm-kmod's newest tag carries Linux 6.14, and FreeBSD installs 6.12 (R3 §3, §4).
- **The display code comes with it.** amdgpu's display core, `amd/display`, is 686,582 lines
  (R3 §3). Linux builds it in by default (`DRM_AMD_DC`, "default y",
  `linux-7.3/drivers/gpu/drm/amd/display/Kconfig:7-9`), and so does this design, from the
  first build. Two things follow for RenkuOS:
  - **It needs floating point in the kernel.** The display code of every RDNA card (DCN) is
    built only with `DRM_AMD_DC_FP`, "Floating point support, required for DCN-based SoCs"
    (`display/Kconfig:28-31`; `display/dc/Makefile:27-35`). It calls
    `kernel_fpu_begin`/`kernel_fpu_end` with preemption off (R3 §8.3). Both BSDs map these
    calls onto their own kernel's floating-point functions. RenkuOS has no such API, but on
    x86_64 it seems not to need one: its kernel and add-ons aren't built with `-mno-sse`, and
    it saves FPU state on entry from user mode and around interrupts (R8 §4). *Read, not
    run;* probe P4 (§10.1) checks it on the card.
  - **Linux never keeps the firmware's framebuffer once amdgpu starts.** amdgpu removes it
    from every display-class device before it initializes, display code or not
    (`amdgpu/amdgpu_device.c:3962-3973`). Whether the firmware's picture survives amdgpu's
    start-up on RenkuOS is unknown (R3 §7); probe P5 (§10.1).
- **The rest is large, but taken almost unchanged.** In Linux 7.3:

  | Part | Lines |
  |---|---|
  | `amd/amdgpu` | 383,524 |
  | `amd/pm` | 186,150 |
  | `amd/include`, mostly generated register headers | 5,190,951 |
  | TTM | 11,618 |

- **The part of the Linux kernel API that amdgpu calls was measured by probe P1** (R3 §8),
  from a build of Linux 7.3's amdgpu with its display code:
  - **The layer's size:** amdgpu and the DRM modules it loads call about 735 core-kernel
    functions and variables, not counting 47 build artefacts. They include 231 kernel
    headers directly, and OpenBSD's layer has 211 of those headers.
  - **The code carried unchanged:**
    - amdgpu: 923,868 lines of `.c`, 510,061 of them display code;
    - DRM, KMS, the display helpers, TTM, the scheduler and CEC: 95,431 lines;
    - the fence, dma-buf and buddy code: about 6,500 lines.
  - **What needs RenkuOS kernel support, not just a wrapper:**
    - kernel floating point;
    - a real-time thread for vblank work;
    - paging buffers out (shmem files, shrinkers);
    - user pointers (HMM);
    - file descriptors for DRM objects.

**Licences (D3)** (R5 §1):

- **Acceptable as they are:**
  - amdgpu: MIT;
  - `drm_syncobj`, GEM, the scheduler and the buddy allocator: MIT;
  - TTM and `drm_gpuvm`: dual-licensed, MIT among them.
- **Linux's fence core is GPL-2.0-only:** `dma-fence`, `sync_file` and `dma-buf`. It would
  need a council decision. There are two ways around it:
  - OpenBSD rewrote it under ISC (`openbsd-src/sys/dev/pci/drm/drm_linux.c:3-10`), and its
    amdgpu runs on that rewrite;
  - it can be written fresh.
- **The layer:** the one LinuxKPI file checked is BSD-2-Clause
  (`freebsd-src-15.1.0/sys/compat/linuxkpi/common/src/linux_firmware.c:2`). OpenBSD's layer
  is ISC. Both are acceptable under D3. Other DRM core files, such as `drm_drv.c`, `drm_file.c`
  and `drm_mm.c`, were not checked.

**What each route gives beyond rendering:**

- **K1 has these at once, from Linux:**
  - eviction between VRAM and GTT (TTM);
  - power management (SMU);
  - GPU reset and recovery;
  - every generation amdgpu supports.
- **In K2,** each of these is written again, or left out. R5 §3.2 records that neither RenkuOS
  driver evicts.

**Fit with RenkuOS's review rules** (R4 §10: about 400 changed lines is routine, and 1,000
needs a plan):

- **K2** is a reviewable series in RenkuOS/Source, as idumych's eleven pull requests were
  (R4 §11).
- **K1 can't be reviewed line by line.** It fits a separate package instead:
  - FreeBSD ships drm-kmod as a port, outside its base system
    (`freebsd-ports/graphics/drm-kmod`);
  - the user already prefers a separate package for NVIDIA (R2 §5);
  - D3 sends any copyleft exception to its own package anyway.
- **Not checked:** whether RenkuOSPorts packages kernel add-ons today (R2 §7).

### 2.3 For and against

| Criterion | K1: amdgpu on a layer | K2: native |
|---|---|---|
| All recent AMD cards | **Yes, once the layer works.** Each generation comes with amdgpu | Each generation is new hardware code (§2.2 table) |
| Display: modes, several monitors, hotplug, vsync, planes | **Comes with amdgpu's display code,** for every display generation it supports; needs Linux's mode-setting core and kernel floating point in the layer | Display code written again for each display generation; 686,582 lines in Linux |
| Following new releases | Re-import amdgpu. OpenBSD keeps pace; FreeBSD trails | New cards need new code; Linux's fixes are copied by hand |
| Code to write | The layer, written once | Each generation's hardware code, plus eviction, power management and reset |
| Code to carry | Few changes inside amdgpu | All of it |
| First result on the RX 9060 XT | Late: the layer must be complete enough for amdgpu to start | Also late: PSP, SMU, MES and GFX 12 come first either way |
| Review | A package, not a pull request series | Ordinary pull requests |
| Licence | Fine, if the fence core is ISC or written fresh | Fine |
| Debugging | Linux's code on a kernel it wasn't written for | Our own code |

**Recommendation: K1,** for breadth, for display, and for following Linux. The condition is
that probe P1 shows the Linux API surface amdgpu needs, with its display code, is about the
size the BSDs suggest. **P1 shows it is** (§2.2, R3 §8.6). K2 is no longer a good fallback for the goal: it would need display code
of its own too. If P1 shows a much larger surface, the choice should be made again with that
number.

## 3. Decision 2: how RADV reaches the kernel

### 3.1 The options

- **U1: Linux's amdgpu interface, unchanged, through libdrm.** With K1, the kernel already
  answers amdgpu's own ioctls. RADV uses libdrm_amdgpu (R1 §3.2) and needs no change. libdrm
  needs a RenkuOS port.
- **U2: a RenkuOS interface, with an `ac_drm_*` back end in Mesa.** This is idumych's way
  (R1 §3.1). The back end has to be carried with each Mesa release.

### 3.2 What U1 needs

What libdrm and RenkuOS do differently, and the change for each:

| Difference | Where in libdrm | Change |
|---|---|---|
| No device `mmap()` on RenkuOS (R4 §3) | `drm_mmap` and `drm_munmap` (`libdrm-2.4.134/libdrm_macros.h:70-71`, `:74`), used for every CPU mapping (`amdgpu/amdgpu_bo.c:464`, `:499`). RADV maps only through them (`mesa-26.3.1/src/amd/common/ac_linux_drm.c:978`; R1 §3.1) | A RenkuOS form of these two macros. It asks the device node to map the buffer into the calling team, as radeon_hd does (R4 §3) |
| No major and minor device numbers (R4 §7) | `drmGetMinorType` (`xf86drm.c:1031`), `drmGetDeviceFromDevId` (`:4645`), `drmGetDevices2` (R1 §4.2) | A RenkuOS branch that walks `/dev/gpu` and uses §5's common first ioctl |
| `ioctl()` takes a size (R4 §9) | `drmIoctl` calls `ioctl(fd, request, arg)` (`xf86drm.c:691-699`). RenkuOS's three-argument form passes size 0 (`renkuos-source/headers/posix/unistd.h:384-387`) | None in libdrm. The kernel node takes the size from the request number, which Linux's DRM ioctls encode (`linux-7.3/include/uapi/drm/drm.h:1080`). On RenkuOS that number is in BSD's encoding, whose direction bits are the other way round; the node translates it (M2 §3.5) |
| Negative `errno` (R4 §9) | libdrm returns `-errno` (R1 §4.3) | Turn it around in one place, as idumych's layer does (R1 §4.3) |

- **RenkuOSPorts has no libdrm recipe.** A search of the recipe tree at its pin found no path
  with "libdrm". So U1 adds one. Mesa's recipe would then build RADV against it
  (R1 §4.2).
- **The size of the libdrm port has not been measured.** The OS-specific code is in
  `xf86drm.c` (R1 §4.2).

### 3.3 For and against

- **U1:**
  - RADV is unchanged apart from the surface gate (R6 §2.1), so it follows new Mesa releases
    without work;
  - radeonsi works through the same libdrm, at no cost;
  - the libdrm port is small and kept in one place;
  - it only makes sense with K1, where the kernel speaks amdgpu's interface.
- **U2:**
  - it is the only choice with K2;
  - idumych's layer is the model: 2,182 lines (R1 §3.1);
  - it must be carried with each Mesa release, and it grows with every query RADV adds.

**Recommendation:** U1 if Decision 1 is K1, and U2 if it is K2. NVIDIA is U2 in any case
(§4).

## 4. Decision 3: NVIDIA

Decided in direction, not yet in form. The user prefers **K2 with U2**: NVIDIA's open RM
behind a RenkuOS OS layer, and a new NVK `nvkmd` back end over the RM's client calls (R2).

**Evidence for it:**

- **The RM builds without Linux.** `nv-kernel.o` built here with no Linux header, and uses
  RenkuOS's x86_64 code model (R2 §1.2).
- **The OS boundary is measured:** 437 symbols (R2 §2.1). Most map onto what RenkuOS's
  kernel offers (R2 §2.2).
- **The client interface covers NVK's operations** (R2 §3.2): devices, memory, VA with fixed
  and sparse ranges, channels, doorbell submission, and 64-bit semaphores.
- **Coverage:** it runs any Turing or later GPU
  (`open-gpu-kernel-modules-620.85.02/README.md:183-184`). That is the GSP generation NVK
  aims at.

**Evidence against, or open:**

- **The client interface is tied to the RM's release branch.** The NVK back end moves with
  each branch it targets (R2 §3.1).
- **No open user-space client drives the 3D class through the RM.** The mapping in R2 §3.2 is
  from headers (R2 §7).
- **Mapping into a process:** the OS layer must map memory inside the ioctl, because RenkuOS
  has no device `mmap` (R2 §2.2).
- **Firmware licence:** the GSP firmware may be redistributed only for open-source
  operating systems, unmodified. The 620.85.02 package's own licence is not checked (R2 §4).

**K3, our own GSP client,** would replace the RM's memory manager, channels and client
interface with our own code. It would still depend on NVIDIA's firmware, and follow its
interface, which changes between releases (R2 §6). It costs more code for no gain in
coverage.

**Recommendation:** K2 with U2, as the user prefers. Delivery is a separate package (§9). Two
choices stay open until the NVK back end is written:

- **Sync:** NVK's back end uses the RM's semaphore surfaces directly, or the RM's OS layer
  signals the shared sync objects of §5. The second gives NVK the same sync provider as RADV.
  Neither has been tried (R5 §3.4).
- **Host import,** for zero-copy (R6 §3.2): the RM can import user memory
  (`NV01_MEMORY_SYSTEM_OS_DESCRIPTOR`). NVK itself would also need the extension.

## 5. Decisions 4 and 5: the shared core and sync objects

**What every driver repeats today** (R5 §3):

- the device node;
- firmware loading;
- mapping into the calling team;
- area import;
- sync objects;
- the user-space wrapper for these.

**What the target programs require** (R5 §3.4):

- **DXVK requires timeline semaphores.**
- **vkd3d-proton requires Vulkan 1.3,** and can share its fences.
- **RADV offers timelines only on a kernel timeline wait.** Without one, a debug build also
  stops at the WSI's present-wait assert (R6 §2.5).
- **Mesa's emulated timelines** can't be shared between teams, and defer every submission
  (R5 §3.4).

**Recommended: a `generic/gpu` kernel module**, loaded with `get_module`, as the DPC module is
(R5 §4). It holds:

| Part | What it does | Who uses it |
|---|---|---|
| **Sync objects** | A 64-bit timeline per object, with Linux's `drm_syncobj` semantics: wait any or all, with a timeout; wait for a point to be submitted; a file descriptor for sharing between teams over Unix sockets (R4 §3). The fence core under it is written fresh or taken from OpenBSD's ISC code (§2.2). | amdgpu's `dma_fence` and `drm_syncobj` under K1; the RM's OS layer, if NVK takes that choice (§4); pvr |
| **Device node convention** | `/dev/gpu/<driver>/<n>`, never `/dev/graphics/` (R4 §8). One common first ioctl, at the same number in every driver: interface version, PCI IDs, bus position, driver name (R5 §3.1) | every GPU driver; libdrm's RenkuOS branch; the NVK back end |
| **Firmware loading** | A name relative to `data/firmware`, searched in the user, non-packaged and system folders, with a log line naming the file found (R5 §3.6) | amdgpu's `request_firmware`; the RM's `nv_get_firmware`; pvr; radeon_hd |
| **Mapping into a team** | Map a buffer into the calling team from an ioctl, and remove it on close (R5 §3.2) | all |
| **Area import** | Check an area of the calling team, clone it, lock it, return its physical runs. atomozero's `import_area` is the model (R6 §3.2) | RADV's user-memory import; pvr; zero-copy (§6) |

- **Why `drm_syncobj` semantics:**
  - under K1, amdgpu needs them anyway;
  - with them, Mesa's existing DRM sync provider works through libdrm for every driver
    (R1 §4.1), so no RenkuOS sync provider has to be written.
- **The Linux sources:** `drm_syncobj.c` is MIT. Its fence core is not (R5 §1).

**Open points:**

- **How the sync objects are reached.** On every GPU node, with the shared module answering
  the sync object ioctls? Or on one `/dev/gpu/sync` node? This has to be settled when the
  module is written.
- **How amdgpu's `dma_fence` and `dma_resv` use sits on a fresh fence core.** OpenBSD shows it
  works for amdgpu (R5 §1). How OpenBSD did it has not been read in detail.
- **D3 for a rewrite after `drm_syncobj.c`'s design.** Whether that needs a council decision
  was not asked (R5 §5).

## 6. Decision 6: presenting

From R6.

- **First, M5: Mesa's buffer copy, with three fixes:**
  - the RenkuOS back end waits for the copy's fence;
  - the copy lands in host-cached memory that is not device-local;
  - each GPU driver offers the surface (R6 §2.7).

  RADV also needs an SDMA ring and a semaphore between queues. `RADV_DEBUG=nodma` avoids
  them during bring-up (R6 §2.4).
- **Then zero-copy, Z1.** The GPU writes each frame into a cloneable area of the application,
  with a `BBitmap` on it. Mesa's WSI already supports this through `alloc_shm`. It needs host
  import: RADV over the shared area import; NVK once its back end adds it (R6 §3.2).
- **The goal is beyond Z1: frames scanned out from GPU memory** (§1). Z1 still has app_server
  copy each frame onto the screen with the CPU (R6 §3.5). Scanning out needs the display
  driver and app_server's compositor (§8), so it is part of Decision 8.
- **Z2 is not recommended.** It would hand app_server the driver's own mapping, which needs a
  new kernel option and a change in every winsys. It also undoes radeon_hd's choice to keep
  team mappings private (R6 §3.3).
- **OpenGL:** on NVIDIA, zink's Vulkan swapchain path (kopper) gets a RenkuOS case, so
  OpenGL and Vulkan present the same way. On AMD, OpenGL is radeonsi, presented through
  RenkuOS's EGL driver (corrected 2026-12-14; M10 note). atomozero's zink-specific EGL code would move there (R6 §4).
  *Not verified:* what the EGL driver needs for this.

## 7. Decision 7: idumych's and atomozero's work

The design isn't shaped to fit either. What follows for each, under the recommended design:

- **idumych's radeon_hd** (merged; R4 §11):
  - **It keeps its role for older cards.** It stays the display driver for the cards in its
    table that amdgpu doesn't take, and the GFX8 render node for Stoney Ridge.
  - **RDNA cards would go to amdgpu.** idumych's render node lacks what RADV needs on them:
    more rings than gfx ring 0, timelines, sharing, user memory, and real VRAM (R5 §4).
  - **Its patterns carry over:** mapping into the team as a `B_KERNEL_AREA`, freeing in the
    free hook, deferred release (R5 §3.2).
  - **Open:** radeon_hd's table reaches the first RDNA generation, so on those cards both
    drivers would claim the same PCI device. With display in amdgpu, amdgpu should take them
    whole. Where the line is drawn was not read (R4 §12).
  - **Later:** amdgpu could also replace the GFX8 render node. That is for idumych and the
    RenkuOS maintainers to decide.
  - **Under K2 instead:** the render node is split from its hardware code, and gains the
    pieces above (R3 §5).
- **atomozero's PowerVR** (pull requests #712 and #719, open):
  - **Kernel:**
    - the shared sync objects replace synchronous submission and Mesa's timeline emulation
      (R5 §2);
    - `IMPORT_AREA` becomes the shared area import;
    - the node gets the common first ioctl.
  - **Mesa:** pvr gets the surface and R6's fence fix (R6 §4).
  - **OpenGL:** moves to kopper (§6).

  These would be offered to atomozero as changes. Their pull requests are still open.

## 8. Decision 8: display

The goal of §1, for every recent card. Read for this document from `renkuos-source` and
`linux-7.3`, then researched in [R8](research/R8-display.md) (2026-12-04); §8.3 and §8.4
take R8's results.

### 8.1 What RenkuOS has

- **The accelerant interface covers modes, monitors and the retrace**
  (`headers/os/add-ons/graphics/Accelerant.h`):
  - required: mode list, set and get mode, frame buffer config, pixel clock limits
    (`:38-44`);
  - optional: the retrace semaphore (`:35`), moving the display within the frame buffer
    (`:46`), preferred mode, monitor info and EDID (`:52-54`), brightness (`:55-56`).
  - **Not found in the hooks:** anything for a second output or for hotplug events.
- **app_server drives one screen.** "Eventually we will loop through drivers until one can't
  initialize in order to support multiple monitors. For now, we'll just load one and be done
  with it" (`src/servers/app/ScreenManager.cpp:197-199`). It loads one accelerant
  (`:205-211`), and doesn't act on driver changes yet (`:257`).
- **idumych's compositor** (RenkuOS/Source `main`; page flipping is commit `8a826147`,
  2026-11-15):
  - it builds the screen from the windows' off-screen buffers, at most once per refresh,
    "after the vertical retrace where the driver can wait for it"
    (`src/servers/app/Compositor.h:32-33`);
  - it flips between two pages by moving the display within the frame buffer
    (`B_MOVE_DISPLAY`, `drawing/interface/local/AccelerantHWInterface.cpp:416`, `:597`).

  That is the natural place for vsync, and later for showing a window's GPU buffer directly.

### 8.2 What each driver brings

- **AMD under K1:** amdgpu's display code (§2.2). It is a KMS driver: it plugs into Linux's
  atomic mode-setting core (`linux-7.3/drivers/gpu/drm/amd/display/amdgpu_dm/amdgpu_dm.c:93`,
  `:2125`). So the layer also carries Linux's KMS core: P1 measured the DRM core at 51,585
  lines of `.c`, the KMS helpers at 12,512 and the display helpers at 14,440 (R3 §8.2). On the
  RX 9060 XT's DCN 4.0.1, it gives:
  - 4 CRTCs and 4 hotplug lines;
  - per CRTC, a primary plane and a cursor plane, and up to 3 overlays;
  - GFX12 scanout modifiers;
  - variable refresh and HDR properties (R8 §3).
- **NVIDIA:** NVIDIA's display code is `src/nvidia-modeset` (NVKMS), 110,109 lines (R2 §1.1),
  under ogkm's licence. R2 left it out as "not needed for rendering". With display in the
  goal, it goes into the NVIDIA package. On Linux, programs reach it through `nvidia-drm`, a
  KMS driver in the same release (`open-gpu-kernel-modules-620.85.02/kernel-open/nvidia-drm/`,
  MIT notice at `nvidia-drm-drv.c:4`), which FreeBSD ports as well
  (`freebsd-ports/graphics/nvidia-drm-kmod/pkg-descr:1`). NVKMS is MIT, and has a kernel
  API that `nvidia-drm` builds on (R8 §5). R8 recommended carrying `nvidia-drm` on the
  layer's DRM core (option N1). **The user chose N2 (2026-12-04):** NVKMS's own ioctl
  interface, with an NVIDIA-only display path in app_server. `nvidia-drm` is not carried,
  and the NVIDIA package doesn't depend on amdgpu's DRM core.

### 8.3 The options

- **One accelerant over Linux's KMS interface,** through the RenkuOS libdrm of §3. It sets
  modes, reads EDID, turns vblank events into the retrace semaphore, and flips buffers. The
  same accelerant serves every driver that speaks KMS: amdgpu, and NVIDIA if `nvidia-drm` is
  carried too.
- **A RenkuOS display interface per driver,** with an accelerant for each, as radeon_hd has
  today.

- **app_server speaking KMS itself** (added by R8): a new `HWInterface` over libdrm, one
  `Screen` per output, vblank and hotplug read from the card's descriptor, framebuffers and
  planes for scanout.

**Correction (2026-12-04, R8 §10):** R8's first pass missed RenkuOS's own multi-monitor
proposal (`renkuos-planandgovernance/multi-monitor-design.md`, a draft for team review). That
proposal adds a head API to the accelerant: several heads, a whole-layout check before
setting, a retrace and a hotplug semaphore per head. It keeps the version 1 hooks for
`BWindowScreen`. That answers the single-display objection below.

- **R8 now recommends** a KMS accelerant (amdgpu) and an NVKMS accelerant (NVIDIA, 8a), both
  implementing the head API.
- **What the proposal lacks for this goal:** scanout of a program's GPU buffer, per-head
  overlays, flip completion for programs, variable refresh and HDR. These would be offered to
  it as additions.
- **Status: chosen by the user, 2026-12-04 (§12),** with one condition. Several monitors are
  designed in from the start but not switched on until RenkuOS supports them. In practice:
  - **The accelerants are built around heads inside.** That means per-head state, a
    whole-layout check, and a retrace per head.
  - **Until RenkuOS has the head API, they expose only the version 1 hooks.** Those drive
    one display, the primary head.
  - **When the head API lands in RenkuOS/Source,** the accelerants add its hooks, following
    the API as merged, not the draft.
  - **Until then, the other heads stay off.** A monitor plugged into one of them is not lit.
    Replugging the primary monitor is handled inside the accelerant: it re-reads the EDID
    and sets the mode again.
  - **What doesn't wait:** modes and refresh rates, vsync and scanout from GPU memory.

  The first recommendation and its reasons follow, for the record.

**First recommendation (R8 §7): app_server speaks KMS itself.**

- **Why not one accelerant over KMS:** the accelerant hooks describe one display with its
  own frame buffer, and have nothing for outputs, hotplug or scanout of other buffers
  (R8 §1.1). Each of these would go through private hooks, which would make the accelerant
  an RPC layer over libdrm inside app_server's own team.
- **What app_server already has:** a list of screens, screen-change messages to windows, and
  a compositor that waits for the retrace (R8 §1.2-1.3).
- **What stays an accelerant:**
  - drivers without KMS: VESA, the EFI framebuffer, radeon_hd's older cards, intel_extreme;
  - a small KMS accelerant for `BWindowScreen`, which loads and clones app_server's
    accelerant (R8 §1.5).
- **NVIDIA** gets a second display `HWInterface` in app_server, over NVKMS's ioctls
  (`nvkms-api.h:208-267`, R8 §5; option N2, the user's choice). It needs the same things
  from NVKMS that the KMS one needs from KMS: outputs, modes, flips, vblank and
  display-change events.

**In app_server** (RenkuOS/Source pull requests; R8 §7 has the list):

- several screens: one `Screen` per output, and windows across them (`ScreenManager.cpp:197-211`);
- hotplug: the driver reports a change, app_server adds or removes the screen (`:257`). Linux
  signals hotplug with a uevent; the layer needs a RenkuOS replacement, as both BSDs made
  (R8 §2.3);
- vsync per screen, from each output's vblank event, instead of the compositor's fixed
  16,667 µs (R8 §1.3);
- scanout from GPU memory: the compositor shows a full-screen Vulkan swapchain image, or a
  window's buffer on a hardware plane, without copying it. That needs swapchain images in
  memory the display can scan out, which ties back to Decision 6.

### 8.4 Researched in R8 (2026-12-04); still open

R8 answers §8.4's questions from sources ([R8](research/R8-display.md)). Open after it:

- **How an application hands a GPU buffer to app_server** for scanout. app_server's ports
  carry no descriptors (R8 §6.2).
- **NVKMS's OS interface** (32 `nvkms_*` functions) on RenkuOS, for the NVIDIA package
  (R8 §5).
- **When RenkuOS loads a graphics driver** relative to app_server's start (R8 §8).
- **P4 and P5,** on the card.

## 9. Delivery

| Part | Where it goes | Form |
|---|---|---|
| `generic/gpu` core | RenkuOS/Source | a pull request series (R4 §10) |
| amdgpu and the compatibility layer (K1) | its own package | a kernel add-on package, built from a pinned Linux release; how RenkuOSPorts packages kernel add-ons is not checked (R2 §7) |
| NVIDIA's RM, NVKMS and the OS layer | its own package (the user's direction, R2 §5) | built from NVIDIA's release, with that release's GSP firmware; NVKMS's ioctls for app_server's NVIDIA display path (8a) |
| AMD firmware | linux-firmware's `amdgpu/` under `data/firmware/` | a package (R3 §2.3) |
| libdrm with a RenkuOS port (U1) | RenkuOSPorts | a new recipe |
| Mesa changes | RenkuOSPorts' Mesa patches | the WSI fixes and the surface gates (R6); the NVK back end; kopper |
| The display path of Decision 8 (re-opened): with R8 §10, a KMS accelerant and an NVKMS accelerant implementing the head API, and app_server's head-API work as the RenkuOS proposal plans it | RenkuOS/Source, and the driver packages | pull requests; the scanout additions are proposed to the multi-monitor proposal's thread first |
| app_server: several screens, hotplug, scanout | RenkuOS/Source | a pull request series, beside idumych's compositor work |
| pvr and radeon_hd changes | RenkuOS/Source | offered to their authors |

## 10. Bring-up plan

AMD first: its test machine is ready.

**Every gate:**

- is run three times;
- is reported as run or not run, with the RenkuOS build, the card, and who saw the screen;
- has a driver under test installed as a non-packaged add-on.

### 10.1 Probes before the decision

| Probe | What | Decides |
|---|---|---|
| **P1** | Build Linux 7.3's amdgpu, with its display code, as a module on the Linux build host, in a scratch copy. List its undefined symbols with `nm -u`, grouped by provider: the DRM core, KMS, TTM, the scheduler, the fence core, and the Linux kernel. Compare them with OpenBSD's layer. **Done 2026-12-04** (R3 §8): about 735 kernel symbols and 231 headers; OpenBSD has 211 of the headers. | Decision 1: the real size of K1's layer |
| **P2** | A RenkuOS probe that maps BAR0 and reads the IP discovery table from the top of VRAM (R3 §6) | nothing; both routes need it, and it is the first code to run on the card |
| **P3** | Read how OpenBSD's ISC fence code carries amdgpu's `dma_fence` and `dma_resv` use | Decision 5: the fence core's source |
| **P4** | Whether RenkuOS's kernel lets a driver use floating point. **Read 2026-12-04** (R8 §4): on x86_64, FPU state is saved on entry from user mode and around interrupts, and the kernel isn't built with `-mno-sse`. Still to run: a kernel add-on computing with SSE in a thread under load. | Decisions 1 and 8: amdgpu's display code needs it |
| **P5** | On the card, under RenkuOS: watch the screen as amdgpu, with its display code, takes the display over from the firmware's framebuffer. Does a picture stay, or is the screen black until the accelerant attaches? | the bring-up path: whether the machine keeps a screen before the accelerant works |

### 10.2 Milestones (for the recommended design)

| | Milestone | Probe | Gate |
|---|---|---|---|
| **M0** | `generic/gpu` core: firmware loading, node convention, team mapping. Design and security: [M0 note](design/M0-shared-core.md) | a test driver loads a firmware file and maps a buffer into a probe program | the file found is named in the syslog; the mapping is gone after the probe is killed |
| **M1** | The compatibility layer, and amdgpu attaching to the RX 9060 XT, its display code built in | amdgpu's own start-up log | the syslog shows soc24, GMC 12, IH 7, PSP 14, SMU 14, display, GFX 12, SDMA 7 and MES 12 started, each with the version of its firmware file. The machine reboots cleanly. |
| **M2** | Display, one monitor, through the display path of Decision 8 | app_server on amdgpu's KMS | the desktop comes up at the monitor's preferred mode from EDID; every mode the monitor lists can be set from Screen preferences, and back |
| **M3** | Buffer objects and GPU VM, through the RenkuOS libdrm | a libdrm_amdgpu probe: allocate VRAM and GTT, map, write, read back, bind a GPU address | the data matches; a killed probe's memory is freed (`AMDGPU_INFO_VRAM_USAGE`, `linux-7.3/include/uapi/drm/amdgpu_drm.h:1177`, back to where it started) |
| **M4** | Submission, sync objects, recovery | a probe submits a copy on GFX and on SDMA, signals and waits on a timeline sync object, and submits a bad command buffer | the copies match; the timeline waits return at the right points; the bad submission is reset and the next one runs |
| **M5** | RADV | `vulkaninfo`; an offscreen render | `vulkaninfo` lists the card with `timelineSemaphore`; the image matches a lavapipe reference |
| **M6** | Presenting (R6 §5), with vsync | a Vulkan window; a tearing test | it draws correctly when resized, minimized and restored, first with `RADV_DEBUG=nodma`, then without; the compositor waits on amdgpu's vblank, and the tearing test shows none |
| **M7** | Several monitors and hotplug. **Waits for RenkuOS's head API** (Decision 8) | two monitors; unplug and replug one | each gets its own mode and refresh rate; windows move between them; after replugging, the screen comes back as it was |
| **M8** | Frames from GPU memory | a full-screen Vulkan program; a windowed one (Z1, then planes) | the full-screen frame is scanned out without a copy; the windowed one has no CPU copy in the application; frame times measured against M6 |
| **M9** | NVIDIA: the RM package with NVKMS, and NVK's back end, M0–M8 on the RTX 4060 | the same probes, with NVK | the same gates |
| **M10** | OpenGL: radeonsi on AMD ([M10 note](design/M10-opengl.md)), Zink through kopper on NVIDIA | an OpenGL program | it renders on each card |
| **M11** | Wine, DXVK and vkd3d-proton | their probes, as on lavapipe | they pass on each card |
| **M12** | Video decode and encode: VCN 5.0.0, RADV's Vulkan Video, FFmpeg. Design: [M12 note](design/M12-video.md) | FFmpeg with Vulkan: test clips of each codec; an encode; a damaged clip | each decode matches FFmpeg's software decoder frame for frame; each encode reads back above a set PSNR; the damaged clip hangs nothing; the engine gates again when idle |

**Until M2 works,** the machine is reached over ssh, and the screen may stay black (AGENTS.md
§6). P5 says whether the firmware's picture lasts that long.

**Under K2,** M1 to M4 change. The native driver brings up the same blocks (§2.2), and needs
display code of its own for M2. M3 and M4 then run against the render node's own ioctls,
through U2.

## 11. What could change the recommendation

- **P1 finds a large Linux API surface.** It didn't (R3 §8). It would have made K2 for
  RDNA 4 alone the fallback.
- **RenkuOS's kernel can't give a driver floating point** (P4). R8 §4 reads that x86_64
  already allows it. If the run shows otherwise, amdgpu's display code needs that kernel
  change first, or doesn't run.
- **R8 found one accelerant over KMS a poor fit** for several monitors, hotplug and
  scanout, and recommends that app_server speak KMS itself (§8.3). If app_server's
  maintainers don't want libdrm in app_server, the fallback is the KMS accelerant with
  private hooks.
- **RenkuOSPorts can't package kernel add-ons.** Then K1 and NVIDIA both need another way to be
  delivered (§9).
- **The RM's client sequences don't work from user space.** No open client was found to check
  them against (R2 §7).
- **Area limits, or slow team mappings.** Many buffers could hit them on RenkuOS. Not
  measured (R4 §12).

## 12. Decision record

Filled in by the person who decides. Each entry: the decision, the option chosen, the date,
and any condition, such as "K1, if P1 shows …".

| # | Decision | Chosen | Date | Notes |
|---|---|---|---|---|
| 1 | AMD kernel driver | K1: Linux's amdgpu on a compatibility layer, with its display code, in its own package | 2026-12-04 | P1 found the layer bounded (R3 §8) |
| 2 | How RADV reaches it | U1: a RenkuOS port of libdrm; RADV unchanged | 2026-12-04 | |
| 3 | NVIDIA | K2 with U2: NVIDIA's open RM in its own package, a new NVK `nvkmd` back end | 2026-12-04 | confirmed |
| 4 | Shared kernel core | a `generic/gpu` kernel module | 2026-12-04 | |
| 5 | Sync objects | kernel timeline sync objects with `drm_syncobj` semantics, fresh or from MIT and ISC sources | 2026-12-04 | |
| 6 | Presenting | buffer copy with R6's fixes, then Z1; OpenGL through zink | 2026-12-04 | 2026-12-14: on AMD, OpenGL through radeonsi instead (M5 note §5); Zink stays for NVIDIA |
| 7 | idumych's and atomozero's drivers | radeon_hd keeps GFX8 and older cards' display; pvr moves to the shared core and gets the surface | 2026-12-04 | |
| 8 | Display | R8 §10: the RenkuOS head API (`multi-monitor-design.md`), implemented in a KMS accelerant (amdgpu) and an NVKMS accelerant (NVIDIA); scanout hooks proposed as additions | 2026-12-04 | display is in the goal. Re-decided after R8 §10 (the first choice, app_server speaking KMS itself, was made before R8 had read the proposal). **Several monitors are designed in, and switched on when RenkuOS has the head API**; until then the version 1 hooks drive the primary head. |
| 8a | NVIDIA's display path | N2: NVKMS's own ioctls, an NVIDIA-only display path in app_server | 2026-12-04 | R8 had recommended N1 (`nvidia-drm`) |
| 8b | Handing a GPU buffer to app_server | (a): PRIME descriptors of the gpu module's kind over a Unix socket beside app_server's port link; the peer team from `SO_PEERCRED` | 2026-12-15 | M8 §3. Needs no new kernel interface; app_server's maintainers still have to accept a second channel per client (G2's proposal) |
| S1 | What "privileged" means in imported code (`capable()`, `os_is_administrator()`) | false for every program; only the kernel and the drivers' own kernel clients are privileged | 2026-12-04 | R9 §7's recommendation; every program is uid 0 today. Which of NVIDIA's 265 privileged control calls NVK and NVKMS need is listed before M9 |
| S2 | Who holds the display | the first opener of each display node (app_server) is master; full-screen programs get a lease from it | 2026-12-04 | R9 §7's recommendation. Relies on app_server opening the node first, which is not verified yet (R9 §9) |
| S3 | High GPU priority | the master only; `capable(CAP_SYS_NICE)` is false | 2026-12-04 | R9 §7's recommendation |
| S4 | No IOMMU | proceed without one; every DMA address goes through the shim's `dma_map_*` functions | 2026-12-04 | R9 §7's recommendation. An IOMMU for RenkuOS is a separate kernel project to propose, not a prerequisite |
| S5 | Descriptors and teams | render and display node descriptors work only in the team that opened them; dma-buf, sync_file and lease descriptors can be passed | 2026-12-04 | R9 §7's recommendation; passing goes through Decision 8b |

**Security.** R9 is the project's security model (AGENTS.md §9). Its checklist (R9 §8) applies
to every milestone (§10.2) and every pull request. S1–S5 above choose how imported privilege
checks are answered on RenkuOS; they were decided on 2026-12-04.

## Licences of the sources drawn on

As in R1–R6 for the sources they cite. Added here:

- **Linux 7.3's amdgpu and its display Kconfig:** the MIT notice (R3).
- **libdrm:** MIT (R1).
- **FreeBSD's LinuxKPI:** BSD-2-Clause for the file checked.
- **OpenBSD's `drm_linux.c`:** ISC (R5).
- **NVIDIA's open modules' README:** part of ogkm, MIT except where noted (R2).
- **RenkuOS's `unistd.h`, `Accelerant.h` and app_server:** MIT, as RenkuOS/Source's
  Haiku-derived code (R4); `Compositor.h` carries an MIT SPDX line.
- **Linux's KMS core files:** read for facts in R8. Their licences were not checked file by
  file; amdgpu's display code carries the MIT permission notice. NVKMS and `nvidia-drm` are
  MIT (R8 §5).
