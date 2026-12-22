# M8 (plan step G): frames from GPU memory

Copyright 2026, rations.

After M6 and A1, a Vulkan window on amdgpu works and is paced by the retrace, but its frames
cross the CPU twice. This note plans how they stop doing that, in three steps:
- **G1**, Z1 of Decision 6: the GPU writes each frame straight into the window's bitmap;
- **G2**, M8's first gate: a full-screen frame scanned out with no copy;
- **G3**, a compositor that draws with the GPU: an app_server project to propose to the
  RenkuOS team.

G1 can be built in this project's own trees. G2 and G3 change app_server, so they are
proposals that need its maintainers. This note is the design. G1 is built and was run on
the card on 2026-12-15 (§6.1); G2 and G3 are not built.

Sources:
- RenkuOS at `c661e7e8` (`renkuos-source`);
- Linux 7.3 (`linux-7.3`);
- libdrm 2.4.134 (`libdrm-2.4.134`);
- Mesa: the dev tree `mesa-renku-dev` at `7f4283c`, on Mesa 26.3.1;
- the Vulkan specification 1.4.369 (`Vulkan-Docs-1.4.369`);
- atomozero's PowerVR driver at `1d19807` (`atomozero-powervr`), as a RenkuOS example of
  importing an area.

## 0. In short

- **Today a RADV frame is copied three times** (§1):
  1. by the GPU, into a host buffer;
  2. by the CPU, into a `BBitmap`;
  3. by the CPU again, when app_server draws the bitmap.
- **G1 removes the second copy** (§2):
  - Mesa's WSI already imports memory from the back end as the blit's destination
    (`alloc_shm`).
  - The RenkuOS back end hands it an area with the window's `BBitmap` on it.
  - That needs amdgpu's user pointers, which are off. The design turns them on in a
    RenkuOS form: the kernel holds a clone of the program's area while the GPU buffer lives.
    The pages are wired, and counted against M3's limits. amdgpu's own code is unchanged.
- **G2 removes the other two** for a full-screen window (§3):
  - It needs Decision 8b, how a GPU buffer reaches app_server. Chosen: PRIME
    descriptors, the gpu module's descriptor kind from M4, passed over a Unix socket beside
    app_server's port link.
  - app_server, as master, flips the buffer onto the primary plane.
- **G3** is a proposal only (§4).
- **The person's decisions:** §7. The clone and the Unix socket were chosen on 2026-12-15.

## 1. Where a frame goes today

- **Copy 1, GPU:** Mesa's buffer blit copies the rendered image into a host buffer
  (`wsi_configure_cpu_image`, `src/vulkan/wsi/wsi_common.c:3625-3662`). M6 made that buffer
  host-cached, not device-local (M6 note).
- **Copy 2, CPU:** present waits for the blit's fence, then copies the buffer row by row into
  the swapchain's `BBitmap` (`src/vulkan/wsi/wsi_common_renku.cpp:466-481`, `:548-565`).
- **Copy 3, CPU:** app_server draws the view bitmap onto the screen each time the window is
  redrawn (R6 §3.5).
- At 3840×2160, copy 2 alone moves about 33 MB a frame, about 2 GB/s at 60 frames a second.
  That is arithmetic, not a measurement.

## 2. G1: the GPU writes into the window's bitmap

### 2.1 Mesa

- **Mesa already has the path.** With an `alloc_shm` callback, a CPU-image swapchain with a
  buffer blit imports the back end's memory as the blit's destination:
  - `VkImportMemoryHostPointerInfoEXT`, `HOST_ALLOCATION_BIT_EXT`
    (`wsi_common.c:3164-3176`);
  - with the external handle type set when the swapchain is configured (`:3637-3638`).
- **The RenkuOS back end gives it:**
  - per image, an area (`B_FULL_LOCK | B_CLONEABLE_AREA`, readable and writable);
  - a `BBitmap` on that area, with the image's row pitch (R6 §3.2).
- **Present then copies nothing.**
  - It waits for the blit's fence, as now.
  - It calls `SetViewBitmap` with that image's own bitmap.
- **A new rule for acquire** (R6 §3.2): the image whose bitmap is on screen is read by
  app_server whenever it redraws. So it is not handed out again until another image has
  replaced it on screen.
- **A fallback:**
  - RADV offers `VK_EXT_external_memory_host` on every non-virtual GPU (`has_userptr`,
    `src/amd/common/ac_gpu_info.c:1093`; `radv_physical_device.c:867`), even on a kernel
    that refuses the import.
  - So a swapchain whose import fails is made again without `alloc_shm`, on today's copy
    path.
- **The import's size and alignment:** whole pages. RADV asks for 4096 (R6 §3.2), and the
  kernel takes whole pages (§2.2).

#### 2.1.1 What Mesa's own path needed (found while writing it, 2026-12-15)

Upstream uses `alloc_shm` only for software drivers (`wsi_common_x11.c:3228-3232`; Wayland
the same). With a GPU driver's buffer blit the path is never run, and on reading it has
three faults. They are fixed in Mesa's common code, in the dev tree:

- **The wrong object is declared external.** `wsi_configure_cpu_image` puts
  `HOST_ALLOCATION` on the image the application renders to (`wsi_common.c:3637-3641`). RADV
  then turns off DCC for it (`radv_image.c:233-234`). The imported buffer is created with no
  handle types (`:3601`), although the import is bound to it, which
  `VUID-vkBindBufferMemory-memory-02985` forbids (`Vulkan-Headers` `registry/validusage.json`).
  Fixed: the image gets none, the buffer gets `HOST_ALLOCATION`.
- **The size is not aligned.** The buffer's size is a row pitch times the height, rounded to
  1 (`:3645-3648`), and the import uses it as `allocationSize`. It must be a multiple of
  `minImportedHostPointerAlignment` (`VUID-VkMemoryAllocateInfo-allocationSize-01745`).
  RADV passes it to the kernel unchanged (`radv_device_memory.c:131-132`,
  `radv_amdgpu_bo.c:857`), and amdgpu's ioctl refuses a size that isn't whole pages
  (`amdgpu_gem.c:534`). Fixed: `wsi_device_init` reads the alignment, and the
  buffer's size and the import are rounded to it.
- **An import could turn into an export.** Without `alloc_shm`'s memory, a non-zero handle
  type asked for an export, and a host allocation can't be exported. Fixed: only other
  handle types are exported.

The memory type needs nothing: RADV takes a host pointer only into its first cached GTT
type (`radv_device.c`, `radv_GetMemoryHostPointerPropertiesEXT`), which is the type the
RenkuOS back end already picks first (M6; `radv_physical_device.c:557-563`).

### 2.2 The kernel: user pointers held by a clone

**What Linux does:**
- RADV imports through libdrm's `amdgpu_create_bo_from_user_mem`, with
  `ANONONLY | REGISTER | VALIDATE` (`libdrm-2.4.134/amdgpu/amdgpu_bo.c:578-603`).
- amdgpu refuses a writable user pointer without an MMU notifier (`-EACCES`,
  `drivers/gpu/drm/amd/amdgpu/amdgpu_gem.c`, `amdgpu_gem_userptr_ioctl`). It registers
  an interval notifier on the range (`amdgpu_hmm.c:135-139`).
- **No page is pinned.** Before each submission that uses the buffer, amdgpu:
  - finds the range's mapping (`vma_lookup`);
  - refuses a file mapping under `ANONONLY` (`amdgpu_ttm.c:770-795`);
  - faults the pages in with `hmm_range_fault` (`amdgpu_hmm.c:194-215`).
- After the submission it checks that no invalidation came in between
  (`amdgpu_hmm_range_valid`, `:244`). If the program's mapping changed, the notifier has
  bumped the sequence, and the work is redone.
- This needs `DRM_AMDGPU_USERPTR`, which selects `HMM_MIRROR` and `MMU_NOTIFIER`
  (`amdgpu/Kconfig:75-79`). Without it, the register step fails with `-ENODEV`
  (`amdgpu_hmm.h:51-56`), which is the port's state today (`port-config.tsv`).

**What RenkuOS has:**
- **No MMU notifiers:** nothing tells a driver that a team's mapping changed.
- **Deleting an area waits while any of its pages are wired**
  (`src/system/kernel/vm/vm.cpp:3147-3163`, `wait_if_area_is_wired`). So a driver that
  wired the program's own area would make the program's `delete_area` wait for the GPU
  buffer to be freed. A program that frees in the wrong order would hang.
- **A kernel clone of the area:**
  - It shares the area's pages (`vm_clone_area`, `vm.cpp:2805`), and may be wired on its own.
  - The program can then delete its own area whenever it likes. The pages live on in the
    clone until the driver deletes it.
  - atomozero's PowerVR driver imports areas this way (`driver.cpp:340-405`):
    - it accepts only a writable `B_FULL_LOCK` area of the calling team that is not a
      `B_KERNEL_AREA`;
    - it clones the area, checks the clone again, wires it with `lock_memory`, and reads
      its page runs with `get_memory_map_etc`.

**What the Vulkan specification allows:**
- Whether imported memory keeps its pages alive is left undefined. The program must keep
  the range valid for as long as the import exists
  (`chapters/memory.adoc:3034-3037`).
- A platform may refuse memory it can't import, with
  `VK_ERROR_INVALID_EXTERNAL_HANDLE` (`:3029-3032`).

So holding the pages, and refusing memory that can't be held, are both within the rules.

**The design** (a choice; it follows the person's "pin now, Linux-like later" of M3):
- **amdgpu's code is unchanged.** `DRM_AMDGPU_USERPTR` and `HMM_MIRROR` are turned on.
  The layer supplies what amdgpu calls:
  - the interval notifier: `mmu_interval_notifier_insert`, `_remove`, `mmu_interval_read_begin`,
    `_read_retry`, `mmu_interval_set_seq`;
  - `hmm_range_fault`, `vma_lookup`, `mmget_not_zero` and `mmput`;
  - the `mmap_read_lock` pair.
- **`mmu_interval_notifier_insert` takes the hold:**
  - The range must lie whole inside one area of the calling team. The area must be
    `B_FULL_LOCK`, writable by the team, and not a `B_KERNEL_AREA`, as atomozero's check is.
  - That refuses:
    - heap memory (`B_NO_LOCK`);
    - read-only areas such as the commpage;
    - the gpu module's own team mappings of GPU buffers, which are `B_KERNEL_AREA`
      (M0 note).
  - The layer clones the area into the kernel, checks the clone again (the team may have
    resized the area in between), wires the range in the clone, and keeps the clone with
    the notifier.
  - Anything else is refused. The ioctl then fails, and RADV's import gives
    `VK_ERROR_INVALID_EXTERNAL_HANDLE`, as the specification allows.
- **`hmm_range_fault`** fills the page numbers from the clone, for the range asked only.
  `vma_lookup` answers from the holds, not the team's areas: the pages are the hold's
  whatever the team did since (§2.2.1). `vm_file` is never set, since only anonymous areas
  pass.
- **The sequence never moves.** The pages can't change under the clone, so
  `mmu_interval_read_retry` is always false, and nothing calls the invalidate callback.
- **`mmu_interval_notifier_remove`,** when amdgpu frees the buffer, unwires the range and
  deletes the clone.
- **Limits:** the wired pages count against M3's pinned-memory limits for the team (M3 §3.4,
  the GTT side). Past them the import fails with `ENOMEM`, and nothing is held.
- **What the program sees differently from Linux:**
  - If it deletes or replaces the memory while the import exists, the GPU keeps the old
    pages, and the program no longer sees them.
  - On Linux the next submission would fault the new pages in.
  - Either way the program broke the specification's rule. On RenkuOS no other program's
    memory is touched.
- **Later, Linux-like:** the RenkuOS VM project in M3 §3.6 adds notifiers. Then the layer
  calls them, and nothing stays wired. The interface to amdgpu doesn't change.

### 2.2.1 How the layer holds the pages (added 2026-12-15, before the code)

**Linux on the import path, Linux v7.3:**
- amdgpu turns each page number back into a `struct page` (`hmm_pfn_to_page`,
  `amdgpu_ttm.c:807-813`). It builds a scatter list from the pages
  (`sg_alloc_table_from_pages`, `:830-834`) and maps it for DMA (`dma_map_sgtable`, `:838`).
- The buffer's `ttm_tt` is marked `TTM_TT_FLAG_EXTERNAL` (`:1348-1349`), so TTM never
  allocates or frees its pages.
- **Freeing comes in this order:** `amdgpu_gem_object_free` removes the notifier first
  (`amdgpu_gem.c:159-165`), then `ttm_bo_fini`. TTM unmaps the pages for DMA
  (`amdgpu_ttm_tt_unpin_userptr`, `amdgpu_ttm.c:859-875`) only when it destroys the buffer's
  `ttm_tt`, after the buffer's fences have signalled.
- **So the notifier is removed while the GPU may still be writing the pages.** A hold
  released at `mmu_interval_notifier_remove` would let the GPU write pages that RenkuOS had
  handed to someone else.

**The layer's pages** (`layer/src/linux/page.c`): each block of pages is physically
contiguous, aligned to its size, and found by kernel address and by physical address. Each
counts its vmaps, DMA mappings and team mappings.
- **A held page is a block of one page.** Its address is the page's in the kernel's clone;
  its physical address is the page's own. So `page_to_phys`, `page_address`, `vmap` and the
  DMA counts work on it unchanged.
- **One allocation per hold** carries all its blocks.
- **A held block is never freed by `__free_pages`** and never mapped into a team: the
  node's mapping refuses it (M3 T4, "system pages must be the layer's own allocations").
  amdgpu refuses to map a user-pointer buffer anyway (`amdgpu_gem.c:375`, `:622`).
- **A physical page already in any block is refused.** That covers the same memory imported
  twice, so each physical page has one block, and the lookup by physical address stays
  unique.
- **`hmm_pfn_to_page`** finds the held block by physical address, and nothing else.
- **Merging:** Linux merges physically adjacent pages into one scatter entry
  (`lib/scatterlist.c:419-426`). The layer's DMA map takes a range only inside one block
  (`dma.c`, `dma_map_page_attrs`). The layer already keeps a merged entry inside one block:
  `zone_device_pages_have_same_pgmap` answers "same block" (`layer/include/linux/mmzone.h`).
  So two held pages, each its own block, are never merged; they give more entries.

**When a hold ends:**
- `mmu_interval_notifier_remove` marks the hold removed.
- The hold is released once it is removed **and** none of its pages has a vmap or a DMA
  mapping. That is checked under the block lock, at the remove or at the last unmap.
- Release unwires the clone's range, deletes the clone, and returns the team's charge.
  It may block, so it runs on a work item; `mmu_notifier_synchronize` waits for those
  (`amdgpu_drv.c:3234`, at unload).
- **Left over:** a `ttm_tt` can keep page pointers after its hold is released, if the
  buffer was never mapped for DMA. amdgpu doesn't bind a buffer after removing its
  notifier: the next command submission's `amdgpu_ttm_tt_get_user_pages` fails first,
  because `bo->notifier.mm` is NULL (`amdgpu_ttm.c:764-768`, `amdgpu_hmm.c:160-166`). A
  stale pointer read anyway is refused by the block table (`block_of`), as a freed layer
  page is.

**`mm` and the locks:**
- `mmget_not_zero` is true while the program's leader isn't gone (`task.c`, the "teams"
  listener). amdgpu holds the leader with `get_task_struct` (`amdgpu_ttm.c:1357-1358`).
- `mmap_read_lock` is one layer read-write lock over all holds; a release takes it for
  writing. So the VMA that `vma_lookup` gives stays valid until `mmap_read_unlock`.
- **The VMA** spans the hold's range, `vm_file` NULL.

**The checks at insert**, in order:
1. `mm` is the caller's, and the caller is a program, not a kernel thread.
2. The range is page-aligned, not empty, doesn't wrap, and is a user range (`IS_USER_ADDRESS`).
3. `area_for` the start in the caller's team. `get_area_info`: the team's own, `B_FULL_LOCK`,
   `B_WRITE_AREA`, not `B_KERNEL_AREA`, and the range wholly inside it.
4. The limits, charged before anything is held.
5. `clone_area` into the kernel. `get_area_info` on the clone: the same checks again, and
   all pages present (`ram_size`), as atomozero's (`driver.cpp:382-388`).
6. `lock_memory_etc` on the clone's range, writable (`B_READ_DEVICE`). Then
   `get_memory_map_etc` for the physical pages (`vm.cpp:5794`).
7. The blocks, refused if a page is in one already.

Any failure undoes the steps before it.

**Limits** (M3 §3.4's, extended; choices of this design):
- **Per team:** a hold counts against the team's pin budget, shared with its mappings
  (`driver/node.cpp`, `team_pins`), for every client, the master included.
- **All teams:** holds together at most the GTT less one eighth, M3's GTT reserve. Every
  held page is a GTT page to the GPU.
- The driver registers the two checks with the layer. Without them, as in the layer test,
  every hold is refused.

### 2.3 What G1 leaves

Copy 1 stays, and is the GPU's. Copy 3 stays: app_server still draws the bitmap with the
CPU. So G1 halves the CPU's work for a Vulkan window. It also makes `VK_EXT_external_memory_host`
work for any program that imports `B_FULL_LOCK` areas.

## 3. G2: a full-screen frame scanned out

**What it needs** (R8 §6.2):
- the frame's buffer handed from the program to app_server;
- app_server, the display's master, making a framebuffer of it and flipping it onto the
  primary plane at a retrace;
- the render finished before the flip;
- the buffer in a layout the display engine can scan out.

**Decision 8b: how the buffer reaches app_server.** R8 §6.2 lists three options:
- **(a) A Unix socket beside the port link, carrying PRIME descriptors.**
  - M4 made GPU objects real descriptors, of the gpu module's own kind, and they already
    pass over Unix sockets (M4 note §3.3; `SCM_RIGHTS`,
    `src/add-ons/kernel/network/protocols/unix/unix.cpp:315-345`).
  - PRIME was kept closed for this decision (M4 §0). Opening it means the layer installs
    dma-buf files too.
  - app_server learns which team is on the other end:
    - `connect` records the connecting team (`UnixStreamEndpoint.cpp:218`, `:328-330`);
    - `SO_PEERCRED` reports it (`unix.cpp:161-167`).

    So a buffer is tied to the right client without trusting anything the program says.
  - No kernel change beyond opening PRIME.
- **(b) A kernel call that passes a descriptor in a port message.** This is a new kernel
  interface, for every port user, to design and review on its own.
- **(c) A name the master resolves**, like GEM's old `flink`. Any program that guessed a
  name could reach the buffer, and R9's rule is that a program reaches only what it was
  given (AGENTS.md §9). Not recommended.

**Recommendation: (a).** It uses only what RenkuOS and M4 already have, and the descriptor
is the capability. NVIDIA's display path passes surfaces the same way
(`nvkms-api.h:2650-2672`, R8 §6.2).

**The rest of G2:**
- **app_server:**
  - a buffer socket per client;
  - importing a buffer on its display node (`PRIME_FD_TO_HANDLE`, then `AddFB2`);
  - flipping it onto the primary plane while one window covers the screen exactly;
  - its own frames again when that ends.

  This is a proposal to app_server's maintainers, with A1's flip code as the base.
- **The render finished first:** the atomic commit's `IN_FENCE_FD` takes a sync file, which
  M4 already gives.
- **The layout:** the swapchain images become the GPU's own, allocated scannable, and
  exported (`wsi_common_drm.c:579-640`, R8 §6.1), not the CPU images of G1. Which
  modifiers DCN 4.0.1 scans out comes from the primary plane's `IN_FORMATS`. Not read yet.
- **Not designed here:** windows that don't cover the screen. Overlay planes, or G3.

## 4. G3: composition on the GPU (a proposal only)

- app_server draws everything with the CPU, through AGG (`src/servers/app/drawing/Painter/`).
  With A1 it composes on the CPU into a page, then flips.
- A GPU compositor would draw window contents from GPU memory, so copy 3 goes for every
  window, not only a full-screen one.
- This is a change to app_server's drawing model. It is for its maintainers to want and
  shape. Research for the proposal:
  - what Linux compositors use (Vulkan or GL, and how they import client buffers);
  - what app_server's `DrawingEngine` boundary allows;
  - what lavapipe-only machines would keep.

  Not started.

## 5. Security

- **G1's new kernel path is the userptr ioctl,** reachable by every render client.
  - **Which memory:** only the calling team's own writable `B_FULL_LOCK` areas. Never
    another team's, never a `B_KERNEL_AREA`, never read-only memory. So the GPU can't
    write anything the program couldn't write itself.
  - The checks are repeated on the kernel's clone, so a resize in between can't widen the
    range.
  - **Lifetime:** the GPU only reaches pages that the kernel's clone holds. A program
    that frees its memory early can't make the GPU write into freed pages, or into another
    program's.
  - **Denial of service:** wired pages count against M3's per-team limits, and the display
    reserve stays. Past them the import fails and nothing is held.
  - **Sizes:** the address and size must be page-aligned, and the range is checked against
    the area with overflow-safe arithmetic. amdgpu checks alignment and `access_ok` first
    (`amdgpu_gem_userptr_ioctl`).
  - **Teardown:** the clone goes when amdgpu frees the buffer. That happens when the
    program closes the node or dies (M3), or later if the buffer is still busy on the GPU.
    No path frees the pages first.
  - **Program identity:** amdgpu refuses another team's userptr buffer by comparing `mm`
    (M1 note, the program's task; `amdgpu_cs.c:955`). The layer's `mm` is per team and
    can't be forged.
- **G2** opens PRIME descriptors. They give access to a buffer to whoever holds one, which is
  why they pass only by explicit `SCM_RIGHTS` (S5). app_server takes buffers only from the
  team its socket's peer credentials name. Designed in full with G2.
- **Nothing weakens an existing protection.** The program's area keeps its protection. The
  kernel clone is the driver's own. The kernel makes no area cloneable.
- **The swapchain's areas are cloneable,** which app_server's clone for the bitmap needs
  (`BitmapManager.cpp:195-237`). A frame was as exposed before: the bitmaps it was copied
  into are app_server's areas, which are cloneable too (`ClientMemoryAllocator.cpp:271-272`).
  So any program that finds the area's id can read or write the window's frames, as it could
  the bitmap's. That is RenkuOS's model for every bitmap, not this design's; recorded here
  so it isn't forgotten.
- **One side effect, RenkuOS's own:** cloning marks the program's area `B_SHARED_AREA`
  (`vm.cpp:2825`), as every clone does, atomozero's import included. So if the program
  forks after an import, its child shares that area instead of getting a copy. The child is
  the program's own and had a copy of it already; nothing reaches another program. Linux
  has the matching problem the other way: a fork's copy-on-write moves the parent's pages
  away from the GPU.
- **Pages the GPU may still write are never released** (§2.2.1): a hold ends only when its
  notifier is removed and no page of it is mapped for DMA or by vmap.
- **No page is in two blocks.** An import of memory already held is refused, so the counts
  that keep pages alive can't be split between two holds.

## 6. Tests (G1)

- **On RenkuOS, the layer test** (tests/renkuos, test 10), from a program's real areas;
  this is where the area checks are tested, because they need RenkuOS. Each refused:
  - heap memory;
  - read-only memory;
  - a `B_KERNEL_AREA`;
  - a range across two areas;
  - a range past the end;
  - an unaligned address or size;
  - a size that overflows;
  - past the limits.

  Plus the clone surviving the program's `delete_area`; amdgpu's path through the
  notifier, `hmm_range_fault` and `hmm_pfn_to_page`, with a test limit of two pages; and a
  program that exits with a hold, which leaves no clone behind. The same checks are not
  repeated by planted bugs (lighter testing): the host tests' planted bugs cover the layer's
  side.
- **Host, the layer's pages:** a held block is refused by `__free_pages` and by a team
  mapping; a page held twice is refused; a hold with a DMA mapping outlives its remove
  and is released at the last unmap; adjacent held pages aren't merged.
- **On the card:**
  - an import probe: allocate a `B_FULL_LOCK` area, import it, have the GPU write it, and
    read the result on the CPU;
  - then delete the area while the buffer exists: no crash, and no hang;
  - the refusals above, from a real program;
  - then `m6_tear` and `vksurfaceprobe` on the copy-free path, with frame times against M6.

  The load is light: a short window test.
- **Not tested until G2:** PRIME.

### 6.1 Results on the card (2026-12-15)

On an RX 9060 XT (1002:7590), RenkuOS hrev60072+2416. The driver and RADV were installed as
non-packaged files. Each probe ran once, except `m6_tear`, which ran three times. The person
was at the screen.

- **The layer test**, with amdgpu installed but not started: 74 checks, 0 failed.
  - Test 10's four steps all passed: the cases (19 checks), kept (3), after its area was
    deleted (2), and through the notifier (15).
  - Its five refusals of bad requests passed, and nothing was left behind.
  - The syslog had all three log lines, and the pinned firmware loaded. The only error line
    was the expected "no hold kept".
  - The first run failed those five refusal checks. The cause was in the probe, not the
    layer: it compared the layer's Linux error numbers with RenkuOS's `EINVAL` and
    `EFAULT`, which are other values (`headers/os/support/Errors.h:206`, `:212`). The
    probe was fixed, and the layer was not changed.
- **`g1_import`**, on the new driver: 11 checks, 0 failed.
  - All 16,384 words of the GPU's fill were read back through the area.
  - After `delete_area`, the GPU still wrote the held pages, with no crash and no hang.
  - Heap memory, a read-only area, a lazy-lock area and a second import of the same area
    were refused with `VK_ERROR_INVALID_EXTERNAL_HANDLE`.
- **`vksurfaceprobe`**: 34 passed, 0 failures, the same as M6. Its screen reads check the
  frame's colours on the screen, so the copy-free path draws the right pixels. The person
  saw the probe's windows.
- **`m6_tear`**: 601 of 601 frames in 10 s (60.1 a second), and twice 301 of 301 in 5 s.
  - The longest gaps were 16.8, 19.2 and 23.5 ms. M6's run with the same RADV install, but
    copying, had 1,193 of 1,193 frames in 20 s and a longest gap of 144.2 ms. One run each
    way doesn't show where M6's gap came from.
  - The person saw the bars scroll smoothly.
  - While it ran, its team held three "vulkan swapchain image" areas, each 0x1fb000 bytes
    and committed. Those exist only on the import path (§2.1.1), so the frames went
    straight into the window's bitmaps.
- **Temperatures**: the edge sensor read 32 to 33 °C, the junction 33 to 34 °C and the
  memory 54 °C, from 7 W idle to 13 W during `m6_tear`. The fan stayed off.
- **The syslog**: no panic, page fault or hang.
  - One Linux warning, printed once per boot: work queued on a deprecated workqueue. It is
    `pr_warn_once` in `__queue_work` (`kernel/workqueue.c:2333-2336`), so Linux prints the
    same for the same code. The work function is not named, because `%ps` prints a hidden
    pointer here. It has not been looked into.
- **Not measured**: CPU time per frame, with or without the copy. `m6_tear` reports only the
  rate and the longest gap.

## 7. The person's decisions

1. **G1's kernel design** (§2.2): **chosen 2026-12-15**, user pointers held by a kernel
   clone, wired, counted against M3's limits, only for `B_FULL_LOCK` areas.
   - Why not the Linux-like VM project first: G1's memory is a `B_FULL_LOCK` area, wired
     anyway, so notifiers gain G1 nothing. And amdgpu's notifier callback waits for the
     GPU with no time limit (`amdgpu_hmm.c:64-85`, `dma_resv_wait_timeout(...,
     MAX_SCHEDULE_TIMEOUT)`), so every VM path that changes a mapping (unmap, delete,
     resize, protection, fork's copy-on-write, page stealing) would have to be able to
     block on a GPU job. RenkuOS's VM runs those paths with its locks held and has no
     drop-and-retry pattern (M3 §3.6).
   - The Linux-like VM project stays the end state: heap memory, nothing wired. It is done
     later together with M3 §3.6, which changes the same VM paths, and tested on a patched
     kernel before any pull request. It replaces the clone behind the same layer
     functions; amdgpu and Mesa don't change.
2. **Decision 8b** (§3): **chosen 2026-12-15**, (a), PRIME descriptors over a Unix socket
   beside the port link. Needed before G2, not before G1. Not known yet: whether
   app_server's maintainers accept a second channel per client; that is part of G2's
   proposal.
3. **G2 and G3 as app_server proposals:** whether to draft them for the RenkuOS team once
   G1 works, or to wait until H is done. **Answered 2026-12-15:** after H, once everything
   works and the person has tested it.
