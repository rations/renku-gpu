# R6. Presenting: GPU drivers through `VK_RENKU_surface`

**Question** (research plan §4, R6): what changes in RenkuOS's `VK_RENKU_surface` back end, as
RenkuOSPorts applies it to Mesa 26.3.1, for NVK and RADV to present through it with Mesa's
buffer blit. Then zero-copy presentation into app_server, as a later step.

**Status: first pass written 2026-12-04.** From sources only; nothing was built or run. The
design is for every recent card, not only the two test cards, so §2 covers every Mesa Vulkan
driver. What is cited is fact. What is marked *option* is a possible design, for R7 to
decide.

Sources, as pinned in [SOURCES.md](../SOURCES.md): `renkuosports` (the Mesa 26.3.1
patchset), `mesa-26.3.1`, `renkuos-source` (with `src/kits/interface` and `src/kits/app`
added to its sparse checkout for this note), `idumych-radeon-gfx8`, `idumych-mesa-renku`,
`atomozero-powervr`, `atomozero-mesa-recipes`, `open-gpu-kernel-modules-620.85.02`. Unless a
clone is named, `wsi_common*.c` paths are in `mesa-26.3.1/src/vulkan/wsi/`, and
"patchset" means `renkuosports/sys-libs/mesa/patches/mesa-26.3.1.patchset`.

It answers the open point of [R1 §5](R1-nvk-radv-kernel-interface.md) and corrects
[R5 §3.5](R5-shared-core.md): the back end does need changes for a GPU driver.

## 0. Answers in short

- **Mesa's Linux back ends use this path only with software drivers.** X11 and Wayland
  read swapchain images with the CPU only when the driver is a software one
  (`wsi_common_x11.c:3228-3233`, `wsi_common_wayland.c:3946-3957`); GPU drivers take the
  DRM image path instead. The one upstream exception is Windows' GDI path for GPU drivers
  without D3D12 (`wsi_common_win32.cpp:420`), which has the same gaps (§2.3). RenkuOS would
  be the first platform to put RADV or NVK through CPU images, and three gaps follow.
- **Gap 1, a correctness bug: the CPU reads the frame before the GPU has written it.** The
  common present code waits for the copy's fence only for a software driver
  (`wsi_common.c:2889-2892`). The RenkuOS back end then copies the image straight away
  (patchset `:1337`, `:1309-1320`). lavapipe hides this. *Fix:* wait on the image's fence
  in the back end before reading, as X11 does (`wsi_common_x11.c:2555-2559`).
- **Gap 2, speed: the copy lands in memory the CPU reads slowly.** For a GPU driver the WSI
  asks only for host-coherent memory (`wsi_common.c:3080-3090`). On a discrete card that
  picks write-combined GTT for RADV (`radv_physical_device.c:531-537`) and VRAM behind the
  BAR for NVK (`nvk_physical_device.c:1663-1670`). radeonsi's own comment: "Reading from
  VRAM or GTT WC is slow" (`gallium/drivers/radeonsi/si_texture.c:2178`). *Fix:* ask for
  host-cached memory that is not device-local for CPU images, as the WSI already does for
  software drivers.
- **Gap 3, the surface isn't offered.** Each Mesa Vulkan driver lists the platforms it
  offers surfaces for, and none lists RenkuOS (§2.1). The eleven besides lavapipe would each
  need the two-line change lavapipe got (patchset `:1561-1600`).
- **What the kernel must provide, beyond a mappable buffer and a fence (R1 §5, R5 §3.5):**
  - RADV runs the copy on a private SDMA queue on GFX9 and newer (`radv_wsi.c:41-91`), so
    presenting needs an SDMA ring, and a semaphore between two queues
    (`wsi_common.c:2729-2750`, `:2809-2842`);
  - RADV offers `VK_KHR_present_wait2` always (`radv_physical_device.c:756`) but timeline
    semaphores only with kernel timeline sync objects (`:797`). The WSI asserts that
    present-wait implies timelines (`wsi_common.c:183-184`). On a kernel without timelines
    a debug build stops at that assert. This is one more reason for R5's kernel timeline
    sync object.
- **Zero-copy into app_server already fits Mesa's design.** Mesa's WSI can make the copy's
  destination imported host memory (`alloc_shm`, `wsi_common.c:3149-3162`). On RenkuOS
  that memory would be a cloneable area with a `BBitmap` built on it (`Bitmap.h:60`), so the
  GPU writes each frame straight into what app_server draws from. It needs
  `VK_EXT_external_memory_host`:
  - lavapipe, RADV, ANV and atomozero's pvr have it;
  - RADV and ANV only if the kernel can import user memory (`radv_physical_device.c:867`,
    `anv_physical_device.c:562`);
  - NVK doesn't. NVIDIA's RM can import user memory (`escape.c:134-182`), so a new NVK
    back end could add it.

  atomozero's OpenGL path on zink already works this way and reports about 100 to 150
  frames per second in GLTeapot (`mesa-26.2.8-gl-direct.patchset:491-508`). *Option:* the
  same mechanism in the Vulkan WSI, for every driver (§3).

## 1. The back end as it is (lavapipe)

- **A swapchain of Mesa CPU images:** `WSI_IMAGE_TYPE_CPU`, with no `alloc_shm`
  (patchset `:1456-1460`). Two `BBitmap`s per swapchain, allocated by app_server
  (`:1481-1490`).
- **Acquire** hands out any image the application doesn't hold (`:1264-1306`).
- **Present** (`:1325-1369`):
  - copies the image's rows into the bitmap that isn't on screen (`:1309-1323`);
  - gives the image back to the application at once (`:1339-1340`);
  - in FIFO mode, sleeps until one refresh interval after the previous present
    (`:1342-1349`);
  - makes the bitmap the view's view bitmap, then `Sync()`s, so app_server has taken it
    before the other bitmap is written (`:1351-1360`).
- **Present-wait** waits on Mesa's present-id timeline semaphore (`:1371-1377`), which is
  signalled when the GPU side of the present has finished (`wsi_common.c:2657-2669`), not
  when app_server shows the frame.
- **In Mesa 26.3.1 a CPU image always gets a buffer blit,** unless linear images are forced
  (`wsi_common.c:3598-3609`). So even lavapipe renders into an image and copies it into a
  linear buffer, then into the bitmap. For a GPU driver the image is in device memory and the
  copy into a host-visible buffer runs on the GPU (`wsi_common.c:3630-3638`,
  `:3092-3209`).

## 2. What changes for a GPU driver

### 2.1 Offering the surface

- **Each driver gates its WSI on a list of platforms:**

  | Driver | Gate | Source directory |
  |---|---|---|
  | RADV | `amd/vulkan/radv_wsi.h:16-18` | `amd/vulkan`: "All GCN and RDNA GPUs that are supported by the Linux kernel" (`mesa-26.3.1/docs/drivers/radv.rst:57-58`) |
  | NVK | `nouveau/vulkan/nvk_physical_device.h:105-109` | `nouveau/vulkan`: "Kepler ... and later GPUs up to and including Ada", and consumer Blackwell (`mesa-26.3.1/docs/drivers/nvk.rst:9-11`); on RenkuOS, GPUs with a GSP, through the RM (R2) |
  | ANV | `intel/vulkan/anv_api_version.h:7-12` | `intel/vulkan` |
  | hasvk | `intel/vulkan_hasvk/anv_device.c:111` | `intel/vulkan_hasvk` |
  | pvr | `imagination/vulkan/pvr_physical_device.h:30-37` | `imagination/vulkan` (atomozero's JH7110) |
  | turnip | `freedreno/vulkan/tu_wsi.h:19` | `freedreno/vulkan` |
  | v3dv | `broadcom/vulkan/v3dv_device.c:109` | `broadcom/vulkan` |
  | panvk | `panfrost/vulkan/panvk_instance.h:46` | `panfrost/vulkan` |
  | honeykrisp | `asahi/vulkan/hk_physical_device.h:77` | `asahi/vulkan` |
  | kosmickrisp | `kosmickrisp/vulkan/kk_physical_device.h:104` | `kosmickrisp/vulkan` |
  | dozen | `microsoft/vulkan/dzn_private.h:74` | `microsoft/vulkan` |
  | lavapipe | `gallium/frontends/lavapipe/lvp_device.c:72` | software; already patched (patchset `:1577-1589`) |

  All paths are under `mesa-26.3.1/src/`. The RADV, NVK, ANV and pvr lists name Wayland,
  XCB, Xlib and Display only.
- **Behind the gate are the surface and swapchain extensions:** for RADV, `KHR_surface` and
  its relatives (`radv_instance.c:202-209`), `KHR_swapchain` (`radv_physical_device.c:791-795`)
  and present-id and present-wait (`:752-757`). NVK calls `nvk_init_wsi` only behind its
  gate (`nvk_physical_device.c:1741-1745`). RADV calls `radv_init_wsi` always
  (`radv_physical_device.c:2924`).
- **The change per driver** is the one lavapipe got (patchset `:1577-1600`): add
  `VK_USE_PLATFORM_RENKU` to the gate, and `.RENKU_surface = true` to the instance's
  extension table. Then the WSI's `vkCreateSurfaceRENKU` and its swapchain code apply.
- **DXVK refuses a device without `VK_KHR_swapchain`** (patchset `:1569-1570`), so this
  change is needed before any game runs on hardware.
- *Option:* one Mesa commit for every driver, beside the RenkuOS back end, instead of one
  per driver.

### 2.2 The copy must finish before the CPU reads it

- In `wsi_common_queue_present`, the copy is submitted with the image's fence
  (`wsi_common.c:2614-2626`, `:2753-2779`, or `:2839-2842` on a separate queue). Then the
  back end's `queue_present` is called. The common code first waits for the fence only
  `if (wsi->sw)` (`:2889-2892`).
- RADV and NVK pass `sw_device = false` (`radv_wsi.c:99-100`, `nvk_wsi.c:25-27`). lavapipe
  passes `true` (`lavapipe/lvp_wsi.c:45`).
- The RenkuOS back end reads `image->base.cpu_map` at once (patchset `:1310-1320`, called at
  `:1337`). With a GPU driver the copy may still be running, so the window can show a part
  of the previous frame or a torn one.
- **How the other back ends do it:** X11 waits on `chain->base.fences[image_index]` before
  presenting (`wsi_common_x11.c:2555-2559`); the fences are part of every swapchain
  (`wsi_common_private.h:232`).
- *Fix:* in the RenkuOS `queue_present`, wait on `chain->base.fences[image_index]` with
  `wsi->WaitForFences` before the copy. It costs nothing for lavapipe, whose fence is
  already signalled. Later, *option:* do the copy and `SetViewBitmap` on a present thread
  that waits for the fence, as X11's present queue does, so a MAILBOX or IMMEDIATE present
  doesn't block the application.

### 2.3 Which memory the copy lands in

- The copy's destination type is picked by `wsi_select_host_memory_type`
  (`wsi_common.c:3636`). It asks for `HOST_COHERENT`, and adds `HOST_CACHED` only for a
  software driver (`:3080-3090`). The first type that matches wins (`:3032-3051`).
- **RADV on a discrete card:** the first host-coherent type is GTT with `RADEON_FLAG_GTT_WC`,
  write-combined (`radv_physical_device.c:531-537`). The cached GTT type comes later
  (`:557-565`).
- **NVK on a discrete card, Maxwell and newer:** the first host-coherent type is VRAM through
  the BAR (`nvk_physical_device.c:1663-1670`). Cached system memory comes later
  (`:1701-1710`).
- **Why it matters:** the CPU then reads every frame from that memory. radeonsi avoids it
  on purpose: "Reading from VRAM or GTT WC is slow" (`radeonsi/si_texture.c:2178`). How
  slow was not measured.
- *Fix:* for CPU images, select `HOST_CACHED` and deny `DEVICE_LOCAL`, falling back as
  `wsi_select_memory_type` already does (`:3053-3067`). This is a change to the common
  `wsi_configure_cpu_image` (`:3611-3649`), or the RenkuOS back end can set
  `image_info.select_blit_dst_memory_type` after `wsi_swapchain_init`. The first form is
  smaller and also fixes Mesa's GDI path on Windows for GPU drivers without D3D12
  (`wsi_common_win32.cpp:420`, `:841-848`), which has the same two gaps.
- On both drivers the GPU snoops cached system memory (NVK says so at
  `nvk_physical_device.c:1702-1704`; RADV maps that type `RADEON_FLAG_CPU_ACCESS` without
  WC, `:557-565`). Whether the RenkuOS kernel drivers map such memory cached and keep it
  coherent is a kernel design point (R5 §3.2), not yet decided.

### 2.4 Where the copy runs, and what the kernel must provide

- **RADV, GFX9 and newer:** `get_blit_queue` makes a private transfer (SDMA) queue for WSI
  copies (`radv_wsi.c:41-91`, set at `:106`). The present then waits on the application's
  semaphores, signals a semaphore on the application's queue, and the copy on the SDMA queue
  waits on it (`wsi_common.c:2729-2750`, `:2809-2842`). So presenting on RADV needs:
  - an SDMA ring in the kernel driver; idumych's interface has only gfx ring 0 (R5 §4);
  - a semaphore that one queue signals and another waits on.

  `RADV_DEBUG=nodma` (`radv_instance.c:70`) keeps the copy on the application's queue
  (`radv_wsi.c:55`), which is a way to bring up M5 before SDMA works.
- **NVK** sets no `get_blit_queue` (`nvk_wsi.c:17-44`), so its copy runs on the queue the
  application presents from.
- **RADV's `set_memory_ownership`** calls the winsys's `buffer_make_resident` on acquire and
  present (`radv_wsi.c:32-39`, `:105`; `wsi_common.c:2310-2311`, `:2904-2907`). A RenkuOS
  winsys must accept that call.

### 2.5 Acquire and present-wait

- **Acquire** signals the application's semaphore and fence with Mesa's dummy sync, which is
  already signalled, when there is no DRM path (`wsi_common.c:2216-2274`). That is correct
  only if the image is idle when it is handed out. With §2.2's wait it is: the copy has
  finished before `queue_present` gives the image back (patchset `:1339-1340`).
- **Present-wait** (`VK_KHR_present_wait`, `wait2`) uses a timeline semaphore that the copy
  signals (`wsi_common.c:1479-1498`, `:2657-2669`, `:3017-3030`). So:
  - it needs timeline semaphores, and RADV hits the assert of §0 without them;
  - it reports a frame as presented when the GPU has copied it, before app_server has it.
    X11 also counts presents itself and waits for its own counter
    (`wsi_common_x11.c:3055-3076`).
  - *Option:* count completed `SetViewBitmap` calls in the back end and wait on that
    after the semaphore, as X11 does.

### 2.6 What needs no change

- **Formats:** `B8G8R8A8_UNORM` and `_SRGB` (patchset `:1145-1150`). The copy is
  `vkCmdCopyImageToBuffer` of the same format (`wsi_common.c:3225-3233`, `:3275`), so no
  conversion is needed on any driver.
- **Support per queue family** is "yes" for all (patchset `:985-993`). The common code marks
  graphics, compute and transfer families as able to copy (`wsi_common.c:132-136`).
- **The loader's surface path** is the one lavapipe already uses through the patched loader.
  It was tested with lavapipe only (patchset `:740-747`).
- **Resizing, minimizing and covering** are handled by app_server keeping the view bitmap
  (patchset `:702-706`), independent of the driver.

### 2.7 Summary of changes for M5

| Change | Where | Needed by | When |
|---|---|---|---|
| Offer the surface | each driver's gate and instance table (§2.1) | every GPU driver | before any GPU presents |
| Wait for the copy's fence | RenkuOS back end `queue_present` (§2.2) | every GPU driver | before any GPU presents |
| Cached, not device-local destination | `wsi_configure_cpu_image` or the back end (§2.3) | RADV, NVK and any discrete card | M5 |
| SDMA ring and cross-queue semaphore | kernel driver (§2.4) | RADV GFX9+ (or `nodma`) | M3 and M5 |
| Timeline sync objects | kernel (R5 §3.4) | RADV present-wait, DXVK, vkd3d-proton | M3, M8 |
| Present counter | RenkuOS back end (§2.5) | all, for honest present-wait | later |

## 3. Zero-copy into app_server

### 3.1 What app_server can take

- **A `BBitmap` on an area of the application** (`renkuos-source/headers/os/interface/Bitmap.h:60-64`).
  The kit checks that the area belongs to the calling team (`src/kits/interface/Bitmap.cpp:1110-1118`)
  and sends `AS_RECONNECT_BITMAP` (`:1120-1131`).
- **app_server clones that area** (`src/servers/app/ServerApp.cpp:911-936`,
  `BitmapManager.cpp:197-240`, `ClientMemoryAllocator.cpp:389-399`), with write access
  (`src/kits/app/ServerMemoryAllocator.cpp:95-98`). Since `0e59d6f4` (in hrev60072+2416)
  app_server also checks that the area belongs to the client's team, and that the bitmap
  lies inside it (`BitmapManager.cpp:210-214`, `:226-234`).
- **The kernel lets another team clone an area only if it is `B_CLONEABLE_AREA`**
  (`src/system/kernel/vm/vm.cpp:2552-2560`), and never a `B_KERNEL_AREA` (`:2545-2546`).
- So a frame app_server can draw from without a copy is memory in a cloneable area of the
  application. app_server draws view bitmaps with the CPU, so cached system memory suits it
  better than VRAM.

### 3.2 Z1: the GPU writes into an area of the application (import)

- **Mesa's WSI already supports this,** through `alloc_shm`
  (`wsi_common_private.h:61`, `:127`):
  - the back end allocates the memory;
  - the WSI imports it as the copy's destination with
    `VkImportMemoryHostPointerInfoEXT` (`wsi_common.c:3149-3162`), declared at
    `:3621-3623`;
  - Wayland and X11 use it, for software drivers only (`wsi_common_wayland.c:3950-3953`,
    `wsi_common_x11.c:3231`).
- **On RenkuOS:** per swapchain image, the back end creates an area (`B_FULL_LOCK |
  B_CLONEABLE_AREA`), returns its address from `alloc_shm`, and builds a `BBitmap` on it
  with the image's row pitch (`image->base.row_pitches[0]`, which `BBitmap` accepts if at
  least the minimum, `Bitmap.cpp:1084-1091`). Present waits for the fence and calls
  `SetViewBitmap` with that image's bitmap. Nothing is copied by the CPU.
- **A new rule for acquire:** the bitmap on screen is read by app_server whenever it redraws,
  so the image whose bitmap is on screen must not be copied into again. Acquire must skip it
  until another image has replaced it. With two images that still leaves one for the
  application.
- **Which drivers can import host memory** (`VK_EXT_external_memory_host`):

  | Driver | Offers it | What its kernel must do |
  |---|---|---|
  | lavapipe | always (`lvp_device.c:259`) | nothing |
  | RADV | if `has_userptr` (`radv_physical_device.c:867`; set at `amd/common/ac_gpu_info.c:1093`), alignment 4096 (`:2098`) | pin a user range and map it for the GPU: `ac_drm_create_bo_from_user_mem` (`amd/common/ac_linux_drm.c:950-959`), from `radv_amdgpu_bo.c:822` |
  | ANV | if `has_userptr_uapi` (`anv_physical_device.c:562`) | the same, for Intel |
  | pvr (atomozero) | yes, on Haiku (`mesa-26.2.8-gl-direct.patchset:142-152`) | `POWERVR_IMPORT_AREA` (`atomozero-powervr/src/add-ons/kernel/drivers/gpu/powervr_jh7110/driver.cpp:344-400`) |
  | NVK | no: nothing in `nouveau/vulkan`, and `nvkmd` has no host import (`nvkmd/nvkmd.h:162-239`) | see below |

  - **RADV on idumych's winsys:** `has_userptr` is set from `!is_virtio`
    (`ac_gpu_info.c:1093`), but idumych's layer has no import (R5 §3.5,
    `idumych-mesa-renku/src/amd/common/haiku/ac_haiku_drm.c:690-694`). So RADV there would offer the extension and fail on import.
  - **NVK:** NVIDIA's RM imports a user address through `NV01_MEMORY_SYSTEM_OS_DESCRIPTOR`
    (`open-gpu-kernel-modules-620.85.02/src/common/sdk/nvidia/inc/class/cl0071.h:32`). Its
    escape layer locks the pages with `os_lock_user_pages` (`src/nvidia/arch/nvalloc/unix/src/escape.c:134-182`,
    `src/nvidia/arch/nvalloc/unix/include/os-interface.h:174`), an OS-layer call the RenkuOS port has to provide anyway: it is in
    R2 §2.1's list, and Linux's version is `kernel-open/nvidia/os-mlock.c`. A
    new `nvkmd` back end (U2) could offer host import; NVK's common code would also need
    the extension, which upstream NVK doesn't have. *Not verified* beyond reading.
- **The kernel side is R5's area-import helper** (R5 §3.5 *option*). atomozero's
  `import_area` is a working example that suits discrete cards as well: it accepts any
  `B_FULL_LOCK`, writable, non-kernel area of the calling team (`driver.cpp:348-366`),
  clones it, locks it, and takes its physical page runs (`:374-400`). It needs no
  contiguous memory. (The commit message also names `B_CONTIGUOUS`,
  `mesa-26.2.8-gl-direct.patchset:148-149`; the code accepts only `B_FULL_LOCK`.)

### 3.3 Z2: app_server draws from the driver's own mapping (export)

- The WSI would map the copy's destination as usual, find its area with `area_for`
  (`headers/os/kernel/OS.h:105`) and build a `BBitmap` on it. No host import would be
  needed, so it would work for NVK unchanged.
- **But the drivers' mappings are deliberately not shareable.** radeon_hd creates each
  team mapping as `B_KERNEL_AREA` and not cloneable, so the team can't delete, clone or
  reprotect it (`idumych-radeon-gfx8/src/add-ons/kernel/drivers/graphics/radeon_hd/render_node.cpp:1535-1543`). app_server's
  clone would be refused (`vm.cpp:2545-2546`). powervr maps without `B_CLONEABLE_AREA`
  (`driver.cpp:316-323`, the same file as above).
- Z2 would need a new kernel option ("map this buffer cloneable"), a way for the WSI to ask
  for it (Mesa marks WSI allocations with `wsi_memory_allocate_info`,
  `wsi_common.c:3128-3134`), and a change in each driver to pass it on. And lavapipe still
  couldn't use it.

### 3.4 Z1 or Z2

- **Z1** uses a path Mesa already has, one back end for every driver including lavapipe, and
  the kernel part is R5's shared import helper. Its gap is NVK, which needs host import added
  in its new back end and in NVK itself.
- **Z2** needs no Mesa driver feature but a new kernel option, a change in every winsys,
  and a separate path for lavapipe. It weakens radeon_hd's choice to keep GPU mappings
  private to the team.
- *Option, for R7:* Z1, with the import helper in the shared core. Bring up M5 first with
  the copy path and §2's fixes, then switch to Z1 once a driver can import.

### 3.5 Beyond app_server's CPU drawing

app_server still draws each view bitmap to the screen with the CPU. Avoiding that means the
display side: overlays (`BBitmap` already has a framebuffer overlay case,
`Bitmap.cpp:1181-1187`) or a GPU-driven display. That is the "display later" step of the
research plan's §1, not part of R6.

## 4. idumych's and atomozero's work, for all cards

Judged on the merits, as the design is for every recent card (research plan §3, the user's
direction of 2026-12-04).

- **idumych:** no Vulkan presentation; the branch carries radeonsi, OpenGL
  (`idumych-mesa-renku`, nothing RenkuOS-specific under `src/vulkan/wsi` or
  `src/amd/vulkan`). For RADV to present, its kernel interface would need what §2.4 and
  §3.2 list: an SDMA ring, cross-queue semaphores, timelines and user-memory import. These
  are the same gaps as R5 §4.
- **atomozero, Vulkan:** pvr has no surface on RenkuOS. The patch only removes pvr's DRM
  device check (`mesa-26.2.8.patchset:460-501`), and its Mesa 26.2.8 has no
  `VK_RENKU_surface`. With §2.1's change and §2.2's fix, pvr presents like the others.
- **atomozero, OpenGL:** zink frames are rendered into application areas and shown as
  `BBitmap`s, imported with `VK_EXT_external_memory_host`
  (`mesa-26.2.8-gl-direct.patchset:496-506`). That is Z1's mechanism, and it suits all
  cards. What could be better:
  - it is zink-specific code in the EGL driver (`gl-direct.patchset:512-515`), beside the
    Vulkan WSI. zink can present through Vulkan swapchains (kopper), which create surfaces
    for XCB, Wayland and Win32 only (`gallium/drivers/zink/zink_kopper.c:68-80`, `:89-120`).
    *Option:* a RenkuOS case in kopper over `VK_RENKU_surface` with Z1, so OpenGL and
    Vulkan share one path. What the EGL driver would need for that was not read;
  - it reads frames back when the hook is missing (`:504-506`): the same copy path as
    §1, with the same need for cached memory (§2.3).

## 5. Order of work (a proposal for M5)

1. In the RenkuOS back end: wait for the fence (§2.2). Test on lavapipe for no change, then
   on the first GPU.
2. Cached destination for CPU images (§2.3).
3. Offer the surface in RADV (and the others) (§2.1).
4. RADV with `RADV_DEBUG=nodma` until the kernel has SDMA (§2.4).
5. Present counter for present-wait (§2.5).
6. Z1, once the kernel driver can import an area (§3.2).

## 6. Not verified

- Nothing here was built or run. The gaps in §2.2 and §2.3 are from reading; no GPU has
  presented through `VK_RENKU_surface` yet.
- How slow CPU reads from write-combined GTT or the BAR are on these cards. Not measured.
- Whether `alloc_shm` with a GPU driver works in Mesa's WSI as written. Upstream only uses it
  with software drivers (§0); the code path (`wsi_common.c:3149-3170`) was read, not run.
- Whether app_server draws a large view bitmap fast enough for a game at 60 Hz. Not
  measured.
- Whether kopper could drive a RenkuOS surface from the EGL driver (§4).
- NVK host import over the RM (§3.2): read, not written.

## Licences of the sources drawn on

- **RenkuOSPorts' Mesa patches:** the back end file is MIT (patchset `:847-850`).
- **Mesa:** MIT (R1).
- **RenkuOS/Source:** MIT for the files cited (R4).
- **idumych's and atomozero's work:** MIT (R5).
- **NVIDIA's open-gpu-kernel-modules:** MIT except where noted; dual MIT/GPLv2 only when
  linked into a Linux kernel module (R2).
