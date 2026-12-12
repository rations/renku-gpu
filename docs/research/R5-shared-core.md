# R5. A shared core: what every GPU driver needs, and could share

**Question** (research plan §4, R5): what every GPU driver needs, and what could be shared:
buffer objects, GPU virtual memory, sync objects and fences, sharing buffers with the WSI and
app_server, firmware loading, a device node per GPU. Which of these idumych's and atomozero's
interfaces already cover, and how they differ.

**Status: first pass written 2026-12-04, AMD first.** From sources only; nothing was built
or run. What is cited is fact. What is marked *option* is a possible design, for R7 to
decide.

Sources, as pinned in [SOURCES.md](../SOURCES.md): `idumych-radeon-gfx8` and
`idumych-mesa-renku` (radeon_hd, merged into RenkuOS/Source `main`, R4 §11),
`atomozero-powervr` and `atomozero-mesa-recipes` (PowerVR, not merged), `renkuos-source`,
`mesa-26.3.1`, `linux-7.3`, `drm-kmod-6.14`, `openbsd-src`, `dxvk-v3.2`, `vkd3d-proton-3.1`.
It builds on [R1](R1-nvk-radv-kernel-interface.md) (what Mesa asks),
[R2](R2-nvidia-kernel.md) (NVIDIA's RM), [R3](R3-amdgpu-rdna4.md) (the RX 9060 XT) and
[R4](R4-renkuos-kernel.md) (RenkuOS's kernel).

## 0. Answers in short

- **Sync objects are the part that matters most, and neither RenkuOS driver has one in the
  kernel.**
  - DXVK requires timeline semaphores, and vkd3d-proton requires Vulkan 1.3 and builds its
    fences on them (§3.4).
  - RADV only offers timeline semaphores if its sync provider has a timeline wait.
    idumych's provider has none, so RADV on it today would not run DXVK.
  - Mesa's timeline emulation works, as atomozero's pvr uses it. But it "cannot be shared"
    between processes and forces deferred submission (`vk_device.h:251-266`).
  - **A kernel sync object with 64-bit timeline points, which every GPU driver signals and
    any team can wait on, is the clearest candidate for shared code.** It would serve
    RADV, NVK and pvr through one Mesa sync provider.
- **The two RenkuOS interfaces have the same shape:** one client per open file descriptor,
  freed on close; buffer objects by handle; a GPU address space per client; submissions
  that return a sequence number; a wait on that number. They differ in the details
  (§2). Neither shares buffers or sync objects between teams.
- **NVIDIA's RM would use little of a shared core.** It brings its own memory manager,
  address spaces and semaphores: none of the 437 symbols its object file imports (R2 §2.1)
  is a DRM, TTM, dma-fence, dma-resv or sync-file one (`nm -u nv-kernel.o`, from R2's build,
  searched 2026-12-04). It would share the device node convention, firmware loading, mapping into
  teams and, if NVK's back end is built that way, the sync objects.
- **Linux shares more between drivers than RenkuOS would need to at first** (§1): GEM,
  `drm_gpuvm`, the scheduler, TTM, the buddy allocator, dma-fence, syncobjs. amdgpu uses
  the scheduler, TTM and the buddy allocator, but has its own VM code instead of
  `drm_gpuvm`.
- **Licences shape what can be reused** (RenkuOS's D3 rule, R4 §10). Linux's fence core
  (`dma-fence.c`, `sync_file.c`, `dma-buf.c`) is GPL-2.0-only. The layers above it
  (`drm_syncobj.c`, `drm_gpuvm.c`, the scheduler, TTM, the buddy allocator) are MIT or dual
  MIT. OpenBSD rewrote the fence layer under ISC; FreeBSD builds Linux's GPL files as a
  separate module.
- **RenkuOS already has the way to share kernel code:** generic modules, loaded with
  `get_module` (`renkuos-source/headers/os/drivers/module.h:46-47`), as the DPC module is
  (`headers/os/drivers/dpc.h:16`). *Option:* a `generic/gpu` module.
- **Firmware loading is a small, clear win:** both drivers repeat the same folder search
  with different folder lists (§3.6).
- **Finding devices:** both Mesa back ends hard-code their node's path. *Option:* one
  convention (`/dev/gpu/<driver>/<n>`) and one first ioctl that every GPU driver answers,
  so a single Mesa enumeration can find them all (§3.1).

## 1. What Linux shares between GPU drivers

Sizes counted with `wc -l` in `linux-7.3`; licences read from each file's header; users
found by searching `drivers/gpu` for the initialiser.

| Part | Files | Lines | Licence | Who uses it |
|---|---|---|---|---|
| fences | `drivers/dma-buf/dma-fence.c`, `dma-fence-chain.c` | 1,221 + 288 | GPL-2.0-only | every driver |
| reservation objects (a buffer's fences) | `drivers/dma-buf/dma-resv.c` | 818 | MIT | every driver with GEM |
| sync files | `drivers/dma-buf/sync_file.c` | 407 | GPL-2.0-only | |
| dma-buf | `drivers/dma-buf/dma-buf.c` | 1,872 | GPL-2.0-only | |
| sync objects | `drivers/gpu/drm/drm_syncobj.c` | 1,721 | MIT notice (`:6`) | |
| GEM, PRIME | `drm_gem.c`, `drm_prime.c` | 1,768 + 1,118 | MIT notice | |
| GPU VA manager | `drm_gpuvm.c` | 3,206 | GPL-2.0-only OR MIT | nouveau (`nouveau_uvmm.c:1944`), imagination (`pvr_vm.c:589`), msm, xe, panthor. **Not amdgpu** |
| locking many buffers | `drm_exec.c` | 362 | GPL-2.0 OR MIT | |
| job scheduler | `drivers/gpu/drm/scheduler/*.c` | 2,682 | MIT notice | amd (`amdgpu_device.c:2328`), etnaviv, imagination (`pvr_queue.c:1368`), lima, msm, nouveau, panfrost, panthor, v3d, xe |
| VRAM and GTT placement, eviction | `drivers/gpu/drm/ttm/*.c` | 7,628 | GPL-2.0 OR MIT (`ttm_bo.c`) | amd (`amdgpu_ttm.c:2122`), i915, nouveau, radeon, xe and others |
| buddy allocator | `drivers/gpu/buddy.c` | 1,634 | MIT | amdgpu's VRAM manager (`amdgpu_vram_mgr.c:966`), i915, xe; a Rust binding (`rust/kernel/gpu/buddy.rs`), not used by nova-core at 7.3 |

amdgpu keeps its own VM code: `amdgpu_vm.c`, `amdgpu_vm_pt.c`, `amdgpu_vm_sdma.c`,
`amdgpu_vm_cpu.c` and `amdgpu_vm_tlb_fence.c`, 4,768 lines together.

**How the BSDs get the GPL parts:**

- **FreeBSD** builds Linux's `drivers/dma-buf` files as they are, as a module of their own,
  `dmabuf` (`drm-kmod-6.14/dmabuf/Makefile:4`, `:12-19`).
- **OpenBSD** reimplements them under its ISC licence (`openbsd-src/sys/dev/pci/drm/drm_linux.c:3-10`).
  56 functions named `dma_fence_*`, `dma_buf_*` and `sync_file_*` lie between `:1809` and
  `:3408`. It takes Linux's MIT `dma-resv.c` and `drm_syncobj.c` as they are
  (`files.drm:4`, `:78`).

## 2. The two RenkuOS interfaces, side by side

idumych's is `headers/private/graphics/radeon_hd/radeon_gpu.h` in `idumych-radeon-gfx8`
(radeon_gpu below). atomozero's is `headers/private/drivers/powervr_jh7110.h` in
`atomozero-powervr` (powervr below).

| | radeon_hd (GFX8 APU) | powervr (JH7110) |
|---|---|---|
| node | `/dev/gpu/radeon_hd/<n>` (radeon_gpu `:26`) | `/dev/gpu/powervr_jh7110`, one node (powervr `:23`; `driver.cpp:44`, `:2045-2047`) |
| ioctl numbers | from `B_DEVICE_OP_CODES_END + 0x1000` (`:48`) | from `B_DEVICE_OP_CODES_END + 0x5000` (`:34`) |
| version | `RADEON_GPU_IOCTL_VERSION` 1 (`:39`) | `POWERVR_JH7110_API_VERSION` 2 (`:24`) |
| client | one per open fd; freed on close and when the team dies; open with `O_CLOEXEC` (`:9-18`) | one per open fd, with its own address space (`:8-13`) |
| ioctl length | must match the structure (`:19-20`) | |
| buffer create | `BO_CREATE`: VRAM (carve-out) or GTT (locked system pages); largest 64 MiB; 256 MiB of GTT per client (`:206-246`) | `CREATE_BUFFER`: any pages, cloned into the caller's team at once (`:76-84`) |
| CPU mapping | `BO_MAP_CPU` maps the whole BO into the calling team; the driver owns the area (`:261-271`) | at create; cached, or through the uncached alias (`:68-74`; `driver.cpp:301-324`) |
| import from a team | none | `IMPORT_AREA`, for `VK_EXT_external_memory_host` (`:86-98`) |
| GPU VA | `VA_MAP` / `VA_UNMAP`, read, write and execute flags (`:273-302`) | `MAP_BUFFER` / `UNMAP_BUFFER`, in the Rogue heaps (`:100-123`) |
| freeing while in use | the memory and PTEs stay until the client's earlier work is done (`:248-256`, `:333-337`) | |
| submit | `CS_SUBMIT`: up to 4 IBs on gfx ring 0 (`:349`, `:360-388`) | `SUBMIT_JOBS`: geometry, fragment, compute and transfer jobs (`:242-266`) |
| completion | a device-wide 64-bit sequence number (`:330-331`) | a 32-bit sequence per context (`:259-261`) |
| wait | `WAIT` on a sequence, with a timeout (`:390-412`) | `WAIT` on a context's sequence (`:268-277`) |
| errors | a hang timeout; a guilty client; an engine reset (`:339-346`, `:398-401`) | context reset and page-fault flags (`:214-217`) |
| device info | `QUERY_INFO`, shaped after amdgpu's `AMDGPU_INFO_DEV_INFO` (`:414-488`) | `GET_INFO` (`:55-66`) |
| firmware | read from `data/firmware/amdgpu` (`gfx8/Gpu.cpp:213-217`) | read from `data/firmware/powervr` (`PowerVRDevice.cpp:1507-1510`, `:1964-1975`) |

**On the Mesa side:**

| | idumych's `ac_drm_*` (radeonsi) | atomozero's pvr winsys |
|---|---|---|
| finding the device | `open("/dev/gpu/radeon_hd/0")` (`idumych-mesa-renku/src/egl/drivers/haiku/haiku_radeonsi.c:37`) | `access("/dev/gpu/powervr_jh7110")` in a `vk_instance` enumerate hook (`mesa-26.2.8.patchset:256-263`, path at `:2400`) |
| ioctl errors | turned into Mesa's `-errno` (`src/amd/common/haiku/ac_haiku_drm.c:41-53`) | a `VkResult` per call (`mesa-26.2.8.patchset:872-880`) |
| sync objects | a table in the process, each pointing at a sequence number (`ac_haiku_drm_cs.c:165-212`) | a binary sync the CPU signals (`mesa-26.2.8.patchset:2418-2421`) |
| timelines | none (`ac_haiku_drm_cs.c:425-427`) | Mesa's emulation, `vk_sync_timeline` (`:1230-1234`) |
| submission | asynchronous; waits are on the device-wide sequence | synchronous: each submit waits for its jobs (`:1718`, `:1773-1775`, `:1829-1838`) |
| sharing between teams | not supported: export, import, user memory and sync-object fds return `-ENOSYS` (`ac_haiku_drm.c:676-694`; `ac_haiku_drm_cs.c:230-236`) | user memory only (`IMPORT_AREA`) |

The patchset lines are in
`atomozero-mesa-recipes/3rdparty/haikuports/sys-libs/mesa/patches/mesa-26.2.8.patchset`.

## 3. Each part of the core

### 3.1 A device node per GPU, and finding it

- **Where nodes go:** both drivers publish under `/dev/gpu/`, not `/dev/graphics/`, where
  app_server would try them as displays (R4 §8).
- **Finding devices in Mesa:**
  - libdrm's enumeration reads `/dev/dri` and Linux sysfs, and has no RenkuOS branch
    (R1 §4.2);
  - `vk_instance` has an `enumerate` hook for drivers without DRM (R2 §3.2), which pvr's
    patch uses;
  - each back end today knows its one path.
- **What each driver needs at the start:** a version check, the PCI IDs and bus position,
  and the driver's name. radeon_hd returns them in `QUERY_INFO` (`radeon_gpu.h:429-440`);
  powervr has no PCI (`GET_INFO`, `:55-66`); the RM has its own version check (R2 §3.1).
- *Option:* every GPU driver publishes `/dev/gpu/<driver>/<n>` and answers one common
  first ioctl, at the same number in every driver: interface version, vendor and device
  IDs, bus position, driver name. One small Mesa library walks `/dev/gpu` with it and fills
  the `vk_instance` enumerate hook for RADV, NVK and pvr alike.

### 3.2 Buffer objects and CPU mappings

- **What the drivers need:**
  - RADV: domains VRAM, GTT, GDS and OA, with flags such as CPU access and write-combining
    (R1 §3.2);
  - NVK: VRAM or GART, mappable, with a PTE kind and tile mode (R1 §2.2);
  - the RM allocates its own memory objects (R2 §3.2).
- **How RenkuOS can do it, as both drivers show:**
  - a GTT buffer is a kernel area, `B_FULL_LOCK`, whose physical pages are looked up once
    (`render_node.cpp:1129-1163`);
  - it is mapped into a team with `vm_clone_area`; VRAM with `vm_map_physical_memory`,
    write-combined (R4 §3; `driver.cpp:316-323`);
  - `mmap()` of a device doesn't exist on RenkuOS, so the mapping is made by an ioctl and
    its address returned (R4 §3).
- **What the RX 9060 XT changes:** its 16 GiB of VRAM is all behind a 16 GiB BAR (R3 §1.1,
  R4 §0), so all of VRAM can be mapped for the CPU. radeon_hd's carve-out model (VRAM taken
  from system memory, `radeon_gpu.h:28-37`) does not apply.
- **Eviction:** Linux moves buffers between VRAM and GTT through TTM when VRAM is full
  (§1). Neither RenkuOS driver evicts. Without it, an allocation beyond VRAM fails. Whether
  RADV and the target programs work acceptably that way is not known.
- **What could be shared:**
  - per-client handle tables, and the deferred release of memory the GPU may still use;
    radeon_hd keeps both in `render_node.cpp` (`:117-141`, `:163-201`), outside its GFX8
    layer;
  - mapping into the calling team, and tearing that down on close.

  The RM needs the mapping helper too: on Linux, `NV_ESC_RM_MAP_MEMORY` ends in `mmap()`,
  and on RenkuOS its OS layer would map inside the ioctl (R2 §2.2).

### 3.3 GPU virtual memory

- **What the drivers need:**
  - RADV: map, unmap, replace and clear, with page flags and sparse (PRT) pages (R1 §3.2);
  - NVK: binds with sync-object waits and signals, from a queue (R1 §2.2);
  - the RM keeps its own address spaces (R2 §3.2).
- **What exists:**
  - radeon_hd keeps each client's mappings in a sorted array, at most 16,384
    (`render_node.cpp:146-157`). Its GFX8 page tables are behind a small class with an
    allocator interface (`gfx8/GpuVm.h:37-53`, `:86-96`).
  - powervr maps at addresses the client chooses, inside the Rogue heaps
    (`powervr_jh7110.h:415-424`).
- **In Linux,** the VA bookkeeping is shared in `drm_gpuvm` (dual MIT), while each driver
  writes its own page tables. amdgpu doesn't use it (§1).
- *Option:* share the bookkeeping (ranges, splitting, deferred unmap), with a page-table
  writer per GPU family. Only AMD and PowerVR would use it; the RM would not.

### 3.4 Sync objects and fences

**What the target programs require:**

- **DXVK 3.2** lists `timelineSemaphore` as a required feature
  (`dxvk-v3.2/src/dxvk/dxvk_device_info.cpp:935`), and refuses a device that lacks one
  (`:789-797`).
- **vkd3d-proton 3.1** requires Vulkan 1.3 of the device
  (`vkd3d-proton-3.1/include/vkd3d.h:53`; `libs/vkd3d/device.c:2745`). Its fences are
  timeline semaphores (`libs/vkd3d/command.c:397-409`), and they can be created
  `shared` (`:397`).

**What RADV and NVK do:**

- **RADV** advertises `KHR_timeline_semaphore` and `timelineSemaphore` only when
  `has_timeline_syncobj` is set (`mesa-26.3.1/src/amd/vulkan/radv_physical_device.c:797`,
  `:1109`). That is set when the sync provider has a `timeline_wait`
  (`src/amd/common/ac_gpu_info.c:1631`). It falls back to Mesa's emulated timelines
  internally (`radv_physical_device.c:2698-2706`), but still doesn't advertise the
  feature.
- **NVK** sets `timelineSemaphore` always (`src/nouveau/vulkan/nvk_physical_device.c:460`),
  on DRM sync objects (`nvkmd_nouveau_pdev.c:132-135`).
- **The runtime reaches sync objects** through `vk_device::sync`, a
  `util_sync_provider` (`src/vulkan/runtime/vk_device.h:240-241`), which
  `vk_drm_syncobj.c` calls for every operation (`:58`, `:83`, `:96-98`, `:162`, `:177`,
  `:217`).

**What Mesa says about emulated timelines** (`src/vulkan/runtime/vk_device.h:247-299`):

- *emulated*: the timeline "exists entirely in userspace", "cannot be shared", and every
  submission is deferred until its waits can be resolved (`:251-266`; deferred submit mode,
  `vk_device.c:232-234`);
- *assisted*: kernel objects that can wait until a signal is pending, with a submit thread
  (`:268-289`);
- *native*: wait-before-signal handled underneath; "this isn't supported by any Linux
  primitives" (`:291-298`).

**What the RenkuOS drivers have** (§2): sequence numbers in the kernel, sync objects in the
process. idumych's notes say why the sync objects stay in the process: "sharing syncobjs
and sync files between teams needs a kernel object" (`ac_haiku_drm_cs.c:233-234`). Its wait
assumes everything is on one in-order ring (`:276-278`), and waits for an unsubmitted sync
object by polling (`:305-313`). Both would need to change for RDNA 4, which has more than one
ring (R3 §2.2).

**Linux's layers:** dma-fence (a single completion, GPL-2.0-only), a chain of them for
timelines (GPL-2.0-only), and `drm_syncobj` on top (MIT) (§1).

*Option, for R7:* a kernel sync object in the shared core:

- a 64-bit timeline value per object, with waiters on condition variables (R4 §5);
- signalled by each driver when its work completes (radeon_hd signals its sequence numbers
  from its interrupt handler, by R4 §5's reading of its design; the code was not traced);
- waits on many objects, any or all, with a timeout; waits until a point is submitted, for
  Mesa's *assisted* mode;
- handles per client, and a file descriptor for sharing, which RenkuOS can pass between
  teams over Unix sockets (R4 §3);
- one Mesa `util_sync_provider` over it, shared by RADV, NVK and pvr.

That gives RADV native timeline semaphores and lets DXVK run; shared ones serve vkd3d-proton
and, later, app_server. It must be written fresh or from MIT sources: Linux's fence core is
GPL-2.0-only. `drm_syncobj.c`'s semantics are MIT, and OpenBSD's ISC rewrite shows the fence
layer can be redone.

**NVIDIA:** the RM has 64-bit semaphores with CPU waiters (`NV_SEMAPHORE_SURFACE`, R2 §3.2).
An NVK back end could use them directly, or the RM's OS layer could signal the shared sync
objects from the RM's events. Which is better is for R7; neither has been tried.

### 3.5 Sharing buffers with the WSI and app_server

- **The first path needs no sharing.** `VK_RENKU_surface` uses Mesa's buffer blit: the GPU
  copies each frame into a host-visible buffer (R1 §5). The back end then copies the rows
  into a `BBitmap` (`renkuosports/sys-libs/mesa/patches/mesa-26.3.1.patchset:1309-1320`).
  That only needs a mappable GTT buffer and a fence.
  *Correction (2026-12-04, [R6](R6-presenting.md) §2):* it also needs the back end to wait on
  that fence, host-cached memory for the copy, and for RADV an SDMA ring and a semaphore
  between queues.
- **Zero-copy, later (R6).** atomozero's EGL patch already does it for OpenGL on zink:
  - the frames are textures in areas of the application;
  - they are imported with `VK_EXT_external_memory_host`;
  - `BBitmap`s are built on the same areas;
  - "GLTeapot on zink goes from about 100 to 150 frames per second"
    (`mesa-26.2.8-gl-direct.patchset:496-508`).

  `BBitmap` has a constructor that takes an area (`renkuos-source/headers/os/interface/Bitmap.h:60`).
- **So on RenkuOS a shared buffer is an area,** not a dma-buf. The kernel operation needed
  is "make this area of the calling team GPU memory": powervr's `IMPORT_AREA`
  (`powervr_jh7110.h:401-413`), and RADV's `create_bo_from_user_mem`, which is
  `DRM_AMDGPU_GEM_USERPTR` on Linux (R1 §3.2). idumych's layer has no such call yet
  (`ac_haiku_drm.c:690-694`).
- *Option:* area import as a shared helper: check the area, clone it, lock its pages,
  return their physical runs. powervr already does the checks (`driver.cpp:359`, `:374`).

### 3.6 Firmware loading

- **The same code, twice, with different folder lists:**
  - radeon_hd: the system's and the user's non-packaged `data/firmware/amdgpu`, then the
    system's (`gfx8/Gpu.cpp:213-217`);
  - powervr: the system's non-packaged and system `data/firmware/powervr`; the user's
    folder is not searched (`PowerVRDevice.cpp:1507-1510`);
  - two other RenkuOS drivers read firmware their own way (R4 §6).
- **Linux's firmware names map onto these folders unchanged** (R4 §6): amdgpu's 12 files
  for the RX 9060 XT (R3 §2.3); the RM's GSP files under `nvidia/<version>/` (R2 §4).
- **The RM asks for firmware through two calls,** `nv_get_firmware` and `nv_put_firmware`
  (R2 §2.1).
- *Option:* one function in the shared core: a name relative to `data/firmware`, one search
  order (user, non-packaged, system), a buffer returned and later freed, and a log line
  naming the file found.

### 3.7 The user-space side

What every RenkuOS GPU back end in Mesa repeats, or will repeat:

- the four-argument `ioctl`, with RenkuOS's negative `errno` turned into Mesa's `-errno`
  (`ac_haiku_drm.c:41-53`; R1 §4.3, R4 §9);
- finding the device (§3.1);
- the sync provider (§3.4).

*Option:* one small library, or one Mesa directory, for these three, used by RADV's
`ac_drm_*`, NVK's new `nvkmd` back end and pvr's winsys. That is less Mesa code to carry
than one copy per driver.

## 4. Who would use which part

*Option*, as observations for R7.

| Shared part | AMD native driver | NVIDIA through the RM | PowerVR |
|---|---|---|---|
| device node and first ioctl (§3.1) | yes | yes, beside the RM's own escapes | yes |
| buffer handles, deferred release (§3.2) | yes | no: the RM's own objects | yes |
| mapping into the calling team (§3.2) | yes | yes, from its OS layer | yes |
| VA bookkeeping (§3.3) | yes | no: the RM's address spaces | yes |
| kernel sync objects (§3.4) | yes | perhaps: through the OS layer, or not at all | yes, in place of synchronous submits |
| area import (§3.5) | yes | not looked at | yes |
| firmware loading (§3.6) | yes | yes (`nv_get_firmware`) | yes |
| Mesa library (§3.7) | yes | yes | yes |

**For AMD first,** idumych's interface needs these to run RADV on an RX 9060 XT, from R1's
list and what idumych's layer leaves out:

- more than gfx ring 0 (`ac_haiku_drm_cs.c:579-580`): compute and SDMA, with MES mapping the
  queues (R3 §2.2);
- timeline sync objects (§3.4);
- buffer import and export, and user memory (`ac_haiku_drm.c:676-694`);
- larger buffers than 64 MiB, and VRAM of the card's own (`radeon_gpu.h:225-231`, `:28-37`);
- sensor, video and VM-fault queries, which return `-ENOSYS` today (`ac_haiku_drm.c:1224-1238`).

Whether these are added to radeon_hd's node or form a new driver is for R7. R3 §5 found the
render node's shape carries over and its GFX8 hardware layer doesn't.

**Delivery.** A generic kernel module (`module.h:46-47`; `src/add-ons/kernel/generic/` holds
`dpc` and others) can be loaded by each GPU driver. That keeps the shared core separate from
the NVIDIA package the user prefers (R2 §5), which would load it like any other driver.

## 5. Not verified

- Whether RADV works without eviction, on a card whose VRAM is all visible (§3.2). Not
  tried.
- How many areas a team can have, and how fast many mappings are. Searching
  `src/system/kernel/vm` for an area limit found none; nothing was measured (R4 §12).
- Whether RDNA 4 can wait on a 64-bit memory value on the GPU, for Mesa's *native* timeline
  mode. Not read.
- How NVK's queues would use the RM's semaphores. R2 §3.2 maps the calls; nothing was
  written or run.
- DXVK and vkd3d-proton were read for what they require at device creation, not run.
- The licence notes in §1 are from the file headers. Whether a rewrite following
  `drm_syncobj.c`'s design needs a council decision under D3 was not asked.

## Licences of the sources drawn on

- **idumych's radeon_hd:** MIT (`radeon_gpu.h:1-3`). **idumych's Mesa branch:** MIT
  (R1).
- **atomozero's PowerVR driver:** MIT (`powervr_jh7110.h:316-318`, `driver.cpp:1-3`). **Its
  Mesa patches:** the winsys files carry MIT (`mesa-26.2.8.patchset:2413-2416`).
- **Mesa:** MIT (R1).
- **Linux:** per file, in §1.
- **OpenBSD's `drm_linux.c`:** ISC (`:3-10`).
- **DXVK:** zlib/libpng (`dxvk-v3.2/LICENSE:6`). **vkd3d-proton:** LGPL-2.1 or later
  (`vkd3d-proton-3.1/COPYING:4-7`).
  Read only for what they require; nothing is taken from them.
- **RenkuOS/Source:** MIT for the files cited (R4).
