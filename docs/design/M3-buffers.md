# M3. Buffers and GPU virtual memory: design and threats

Plan step B (ARCHITECTURE §10.2, M3): programs allocate buffers on the card, map them for the
CPU and bind them into their GPU address space, through libdrm_amdgpu, as RADV does on Linux.
This note comes before the code (AGENTS.md §9, R9 C15).

Sources: `linux-7.3` and `renkuos-source` (the M0 tree, `c661e7e8`) at their pins
(SOURCES.md). Line numbers are theirs.

## 0. In short

- **A render node, `/dev/gpu/amdgpu/<n>`** (M0 §4), on amdgpu's DRM render minor. Any program
  may open it; DRM itself lets a render client reach only the ioctls marked
  `DRM_RENDER_ALLOW`, and never mode setting or master rights.
- **amdgpu's buffer ioctls unchanged:** `GEM_CREATE`, `GEM_MMAP`, `GEM_VA`, `GEM_WAIT_IDLE`,
  `GEM_METADATA`, `GEM_OP`, `INFO`, `GEM_CLOSE`. Their checks are Linux's.
- **CPU mappings are pinned while mapped** (the person's choice, 2026-12-13: "pin now,
  Linux-like later"). A mapped buffer stays where it is until it is unmapped. Each team, and
  all render clients together, have a limit on pinned memory, so no program can take the
  memory the desktop needs.
- **A buffer in several physical pieces maps as one range:** VRAM as write-combined runs
  inside amdgpu's own write-combined aperture, system memory as cached pages, each page
  checked to be one the layer allocated.
- **The Linux-like version** (mappings that follow a moving buffer) is a later RenkuOS VM
  pull request, behind the same driver interface (§3.6).

## 1. What Linux does

- **Render nodes.** amdgpu sets `DRIVER_RENDER` (`amdgpu_drv.c:3122`), so DRM allocates a
  render minor (`drm_drv.c:777`). Opening it makes a render client: no master
  (`drm_file.c:339-340`, primary clients only). `drm_ioctl_permit` exempts render clients from
  `DRM_AUTH` (`drm_ioctl.c:618`) and refuses them every ioctl without `DRM_RENDER_ALLOW`
  (`:628-629`). amdgpu's buffer, context and submission ioctls all carry it
  (`amdgpu_drv.c:3094-3115`); `AMDGPU_SCHED` is master only (`:3097`).
- **Buffers.** `GEM_CREATE` always asks for cleared VRAM (`amdgpu_gem.c:454-455`); the clear
  needs SDMA's buffer functions and fails with `-EINVAL` without them
  (`amdgpu_ttm.c:2633-2647`), so creation fails rather than handing out old VRAM. System
  pages for a program's buffer are allocated zeroed (`ttm_tt.c:82`, `ttm_pool.c:799-800`) and
  cleared when given back to the pool (`ttm_pool.c:329-335`).
- **CPU mappings.** `GEM_MMAP` returns a fake offset; `mmap` on it goes through
  `drm_gem_mmap`, which checks the file may map that object (`drm_gem.c:1307`), then TTM's
  fault handler inserts each page on first touch. It may drop the memory-map lock, wait for
  the GPU and retry (`ttm_bo_vm.c:44-71`, `:119-150`). When TTM moves a buffer it removes
  every program mapping of it (`ttm_bo_unmap_virtual`, `ttm_bo.c:1308`), and the next touch
  faults the new place in. Nothing is pinned by a mapping.
- **GPU virtual memory.** Each open file has its own GPU VM (`amdgpu_driver_open_kms`);
  `GEM_VA` maps a buffer into it. The kernel validates every address and size there.
- **Usage.** `AMDGPU_INFO_VRAM_USAGE`, `VIS_VRAM_USAGE`, `GTT_USAGE` (`amdgpu_kms.c:804-811`)
  report what is in use; M3's gate checks it returns to where it started after a killed
  client.

## 2. RenkuOS's side

- **A cache may handle its own faults** (`vm.cpp:4505-4512`), but it is called with the
  address space and cache locked and cannot ask for a retry; the VM retries only for its own
  page reads (`:4258-4268`). TTM's wait-and-retry has no counterpart. Hence the pin (§3.3)
  and the later VM change (§3.6).
- **Scattered pages:** `vm_map_physical_memory_vecs` maps a list of physical runs as one
  area, but refuses a memory type (`vm.cpp:2406-2407`) and maps with the area's default
  (`:2473-2474`), which is write-back: right for RAM pages, wrong for VRAM.
- **Memory types cost MTRRs:** every typed physical mapping registers a range
  (`arch/x86/arch_vm.cpp:835-840`), and running out of MTRRs panics (`:515-543`). A range of
  the same type as one it overlaps adds nothing: overlapping ranges of one type are allowed
  (`:570-574`) and the MTRRs are computed over their union (`:332-360`). amdgpu maps its whole
  CPU-visible VRAM write-combined itself (`amdgpu_ttm.c:2164`, through the layer's
  `ioremap_wc`), so a write-combined run inside that aperture costs no MTRR.
- **One range out of several areas:** `vm_reserve_address_range` (`vm.cpp:1861`) reserves a
  range in a team; an area created at an exact address inside it takes that part of the
  reservation (`VMUserAddressSpace.cpp:491-556`, `:571-573`).
- **On this card** (boot log, plan phase 5): 16304M of VRAM, BAR 16384M, so all of VRAM is
  CPU-visible; 16346M of GTT. Cards with a small BAR have little visible VRAM, which the
  limits must allow for (§3.4).

## 3. The design

### 3.1 The render node

- Published by the driver once amdgpu is bound, beside the display node:
  `/dev/gpu/amdgpu/<n>`, `n` counting the bound cards from 0 (M0 §4; radeon_hd's form,
  `driver.cpp:913`). libdrm's port already looks for it there (libdrm dev tree d06cee8).
- **open:** a gpu module client bound to the opening team (M0 §5), then a layer file on the
  card's render minor (`ddev->render`), opened as the display node opens the primary one
  (M2 §3.1): `drm_open` makes it a render client.
- **ioctl:** `GPU_GET_DEVICE_INFO` (kind render, interface DRM); the map and unmap ops
  (§3.3); type `'d'` translated to Linux's encoding (M2 §3.5), then `drm_ioctl`, whose
  `drm_ioctl_permit` decides what a render client may call. No accelerant signature.
- **read, select:** as the display node (DRM events; render clients get none today).
- **close, free:** as the display node: mappings first, then `drm_release`, which frees the
  client's buffers, GPU VM and contexts.

### 3.2 What a render client reaches

Everything amdgpu and DRM mark `DRM_RENDER_ALLOW`, with their own checks. In this step only
the buffer ioctls are exercised; contexts and submission are step C (M4) and get their own
note before they are relied on. Closed here (§3.5): user pointers, buffer sharing by
descriptor, user-mode queues.

### 3.3 Mapping a buffer

`GPU_DRM_MAP {offset, size}` and `GPU_DRM_UNMAP {address}`, as on the display node (M2 §3.3),
with these changes:

1. **Who may map:** the display node's master, as before, and any render client, within the
   limits of §3.4. A non-master client of the display node still may not (it isn't
   authenticated, and pins only through a render node, where the limits apply).
2. **Pin:** `amdgpu_bo_pin(bo, domain)` with the domain the buffer is in now (VRAM or GTT),
   so pinning moves nothing that need not move; a VRAM buffer not yet CPU-visible is moved
   into visible VRAM by the pin itself (`amdgpu_object.c:980-981`).
   Doorbell and MMIO_REMAP buffers are refused, as now (their pages are register BARs).
3. **Faults:** every page through the vma's fault handler, as now; the layer records each
   page's frame and memory type.
4. **The pages** may now be several runs:
   - **VRAM:** every run must lie inside the CPU-visible aperture (the driver's `range_ok`,
     as now) and be write-combined. Mapped as one write-combined area per run, at exact
     addresses inside one reserved range, so the program sees one contiguous range. No run
     adds an MTRR (§2).
   - **System memory:** every page must be one the layer's page allocator handed out
     (`page.c`, its by-physical table) and be mapped write-back, the type of RAM
     (M0 §6.5). Mapped as one area over the list of runs (`vm_map_physical_memory_vecs`).
     Each block counts its team mappings, like its vmaps, and `__free_pages` refuses a block
     still mapped (a leak and a warning, never a page freed under a mapping). With
     `X86_PAT` off (M1 §3.4) amdgpu makes GTT buffers cached
     (`amdgpu_bo_support_uswc`, `amdgpu_object.c:585-605`), so write-back is also what
     amdgpu asks for.
   - **Mixed or anything else:** refused.
5. **The gpu module** gets `map_physical_runs(client, runs, count, memoryType, protection,
   &address, &mapping)`: the same rules as `map_physical` (M0 §6.5): into the client's own
   team, `B_KERNEL_AREA`, `B_SHARED_AREA`, never cloneable or executable, at a random
   address; write-back runs as one area, write-combined runs as one area each in a reserved
   range. One mapping record holds all its areas; `unmap`, close and free delete them all,
   each only if the team still has it (M0 §6.3). If the team unreserves or fills the
   reserved range while it is being mapped (it can do so only to itself), the map fails and
   every area made so far is deleted.
6. **Order at unmap, close and free:** the areas, then the pin, then the reference, as now:
   no page is mapped after its buffer can move or be freed. A system page leaves the
   buffer only after its areas are gone, so TTM's pool reusing it later is safe (this
   replaces M0 §6.1's rule for pages mapped through a device cache).

### 3.4 Limits on pinned memory

A pinned buffer can't be evicted, so pinning is the one new way for a program to hold memory
others need. Choices of this design, recorded with the pull request:

- **A reserve for the display:** render clients together may keep pinned at most the
  visible VRAM less a reserve of one eighth of it, at least 256 MiB, at most half; and the
  GTT less one eighth of it. Checked against amdgpu's own counts (`visible_pin_size`,
  `gart_pin_size`, kept by `amdgpu_bo_pin`), under one lock, so two pins can't both pass on
  the same room.
- **Per team:** at most half of what render clients may pin together, counted over all the
  team's descriptors, so one program can't take it all by opening many.
- **Per client:** M0's mapping limits (count and bytes), set from the card's sizes.
- Past a limit the map fails with `B_NO_MEMORY`; nothing is pinned.
- The display node's master (app_server) is exempt, as now: it pins only what it shows.

### 3.5 What stays closed

- **User pointers** (`GEM_USERPTR`): `DRM_AMDGPU_USERPTR` is off (`port-config.tsv`), so
  amdgpu refuses them. *Corrected 2026-12-15:* this said "as in Linux's build". P1's build
  had it on (R3 §8.1); M1 turned it off, to be designed later. It needs HMM and MMU notifiers
  (`amdgpu/Kconfig:75-79`), and RenkuOS has neither.
- **Buffer sharing by descriptor** (PRIME, sync files): the layer has no descriptors for
  DRM (M2 §3.4). Sharing between programs comes with Decision 8b's descriptor passing.
- **User-mode queues** (`AMDGPU_USERQ*`): they need doorbell pages mapped into the program,
  which the node refuses (§3.3, step 2). Whether amdgpu enables them on this card at all is
  not checked (§6).
- **KFD** (`HSA_AMD`) is off.

### 3.6 Later: mappings that follow the buffer

The same `GPU_DRM_MAP` interface, with the RenkuOS side replaced: a VM cache whose fault
handler may drop the locks, wait for the buffer and restart the fault, and a way to remove an
area's pages without deleting the area, so `unmap_mapping_range` can do what Linux's does.
Then nothing is pinned by a mapping and §3.4's limits go. A RenkuOS/Source pull request to
the VM, designed in its own note.

## 4. Threats and answers (R9 §6.3)

| R9 | Here |
|---|---|
| T1 | ioctl arguments through `drm_ioctl`'s copies over the layer's checked `copy_*_user`; the map ops copied whole by the gpu module; a run list built in the kernel, never taken from the program |
| T4 | No register BAR: doorbell and MMIO_REMAP refused; VRAM pages must lie in the visible aperture; system pages must be the layer's own allocations; anything else refused |
| T5 | VRAM cleared at creation or creation fails (`amdgpu_gem.c:454-455`, `amdgpu_ttm.c:2633-2647`); system pages zeroed (`ttm_tt.c:82`, `ttm_pool.c:329-335`, `:799-800`) and the layer's blocks are cleared when created |
| T6 | A client maps only what `drm_vma_node_is_allowed` lets its file map (`drm_gem.c:1307`): its own objects; no flink on render nodes (`DRM_AUTH` without `DRM_RENDER_ALLOW`) |
| T7 | Pinned and referenced while mapped; areas deleted before unpin; system blocks count team mappings and are never freed while mapped; `B_SHARED_AREA`, so a fork's copy faults instead of reaching the pages |
| T10 | §3.4: a reserve for the display, per-team and per-client limits; amdgpu's own placement limits stay |
| T11 | close and free delete the mappings, then `drm_release` frees the client's objects and GPU VM; a killed probe's usage returns to its start (the gate) |
| T14 | Every refusal from DRM, amdgpu and TTM returned to the program |
| S5 | Each hook checks the caller's team; mappings only into the client's own team |

## 5. Tests (host, lighter)

`tests/host/test_drmnode.c` and the gpu module's tests:
- a VRAM buffer in several runs maps as one range, in order, and unmaps all of it;
- a system-memory buffer maps write-back; a page not from the layer's allocator, a mixed
  buffer, a run outside the aperture, a write-combined system page: each refused and
  undone;
- past each limit (reserve, team, client) the map fails and nothing stays pinned;
- `__free_pages` on a block with a team mapping warns and keeps it;
- the gpu module: a reserved range the team takes away mid-map leaves no area behind.

On the card, the gate (ARCHITECTURE §10.2): a libdrm_amdgpu probe allocates VRAM and GTT,
maps, writes, reads back, binds a GPU address; killed, the usage queries return to where they
started. Run three times.

## 6. Not verified

- Whether amdgpu turns on user-mode queues for GFX 12 here, and what `AMDGPU_USERQ` does
  when their doorbells can't be mapped.
- How RADV behaves when a map fails at a limit (it should report out of memory).
- The cost of `set_mtrrs` on every write-combined run's mapping and unmapping (M0 §6.5);
  measured on the card.
- That every VRAM run's memory-type range merges with amdgpu's aperture range on this
  machine (read, not run).

## 7. As built, 2026-12-13

Built on the VM for hrev60072+2416; run on the card the same day (§8).

**Where:**
- RenkuOS tree: "gpu: map memory in several physical pieces as one range"
  (`map_physical_runs`, `gpu_physical_run`, at most `GPU_MAX_PHYSICAL_RUNS` runs), and its
  test in `gpu_m0test`/`gpu_m0probe` (one page per run, write-back).
- Driver tree: "M3: a render node, and buffers mapped in runs with pins counted":
  - `drmnode.c`: the frames, the runs and the release order;
  - `page.c`: the team-map count;
  - `node_amdgpu.c`: the pins and limits;
  - `node.cpp`: the render node and the team's count.
- libdrm tree: `renkuos/check-buffers.c`, the gate's probe (§5).

**Differences from §3:**
- *The pin's domain:* VRAM if the buffer is in VRAM and allows it, else GTT if it allows
  it, else VRAM. Buffers created without CPU access never reach the pin: amdgpu refuses
  their mapping offset (`amdgpu_gem.c:622-625`). The pin refuses them again.
- *Release order:* the team-map count of a system buffer's pages goes first, then the pin,
  the reference and the file.
- *Per-client limits:* the gpu module's defaults, 16,384 mappings and 64 GiB, not set from
  the card's sizes. (Since 2026-12-20 per team, 65,530 mappings, M0 §6.4: a game reached
  16,384.) The team limit (half of what render clients may pin together, about
  14 GiB on a 16 GiB card) is lower, so it is the one that binds.
- *Past a limit:* the pin returns `-ENOMEM`, which reaches the program as `ENOMEM`
  (`B_NO_MEMORY`).
- *One lock for the team count:* held across the pin, and global, not per team. So render
  clients' maps take turns. A map is at most 1 GiB (`MAP_MAX`). Not measured.

**Host tests run:** the cases of §5 for `drmnode.c` and `page.c`. For the limits, only
the team's budget, as the layer passes it to the pin. Not tested:
- the reserve (`node_amdgpu.c`, which the host tests don't build);
- the per-client limits;
- the gpu module's reserved range taken away mid-map, which needs a second thread
  unreserving during a map.

The suite: 30 tests, 0 failed. Planted bugs: every drmnode and team-map row caught.

## 8. On the card, 2026-12-13

**What ran:** an RX 9060 XT (1002:7590) on hrev60072+2416, the driver (c51a323) and the gpu
module installed as non-packaged files with `install-driver.sh` hold, update and reboot. The
desktop came back through amdgpu (seen by the person at the machine). The log names the
render node: "started, display node graphics/amdgpu_2d0000, render node gpu/amdgpu/0".

**The gpu module's probe** (`gpu_m0probe`, with `gpu_m0test` installed for the run, then
removed):
- *First run:* 86 passed, 3 failed. All three compared module-wide counts with 0, and amdgpu
  shares the module. Read directly: 12 firmware files, which is amdgpu's 11 with MES's
  loaded twice, once per pipe (`mes_v12_0.c:2130-2131`; the log says "Last message repeated
  1 time"); and 1 mapping, app_server's framebuffer.
- *The probe was fixed* to compare with the count at its start, as its other checks do.
- *Second run:* 89 of 89, the scattered-pages checks among them.

**The gate** (`check-buffers`, libdrm tree):
- *First runs:* `amdgpu_device_initialize` failed. The RenkuOS libdrm read devfs's answer to
  `B_GET_PATH_FOR_DEVICE` (the path's length) as a failure, so libdrm_amdgpu took the
  render node for a primary node and asked for `DRM_IOCTL_GET_CLIENT`, which a render node
  refuses. Fixed in libdrm (f1d07b9).
- *Then:* 25 of 25, three times:
  - VRAM and GTT buffers were allocated, mapped, written, read back, unmapped, mapped again
    and bound at GPU addresses;
  - the refusals held: no CPU access, `-EPERM`; another descriptor's handle, `-ENOENT`; its
    offset, `EACCES`; another team's offset, `EACCES`;
  - after the kill, VRAM, visible VRAM and GTT usage were back to where they started within
    3 ms.
- *A fourth run* timed the write and the read apart:

  | Heap | 16 MiB written | 16 MiB read |
  |---|---|---|
  | VRAM | 9 ms | 3.9 s |
  | GTT | 10 ms | 4 ms |

  So VRAM is mapped write-combined and the memory-type range merged with the aperture's
  (§6), and GTT is cached.

**The syslog:** only "client … freed" lines from the runs; no panic or fault.

**Load and temperatures:** no command reached the GPU. Edge, junction and memory read
32/33/52 °C before and 32/34/53 °C after.

**Seen by:** the agent, over ssh. The person saw the desktop come back.

**Not tested on the card:**
- the limits, which would need about 14 GiB pinned to reach;
- a map at a limit, and RADV's answer to it (§6);
- `set_mtrrs`'s cost on each map.

**Left over:**
- libdrm looks for `amdgpu.ids` in `/boot/system/non-packaged/data/libdrm/` and doesn't find
  it, so the marketing name is unknown. That is for the RenkuOSPorts recipe.
- The accelerant's copy of libdrm on the machine still has the old path test. It doesn't
  use that path, and the next driver update replaces it.
