# R1. What NVK and RADV ask of the kernel

**Question** (research plan §4, R1): every kernel call NVK and RADV make, with their
call sites, what each is for, what is optional, and which of them the WSI path needs.

**Answer, in short.**

- **Neither driver calls the kernel all over Mesa.** Each goes through one narrow layer:
  - NVK goes through `nvkmd`, a table of operations on five objects (physical device,
    device, memory, VA range, context). Its only back end is nouveau, about 1,300 lines
    plus a 1,300-line winsys.
  - RADV goes through `ac_drm_*`, about 60 functions in `ac_linux_drm.c`. Mesa already
    builds a second implementation of them for virtio, and idumych's RenkuOS radeonsi
    branch builds a third over the radeon_hd render node.
- **Sync objects go through `util_sync_provider`,** a table of 15 operations. Mesa already
  has implementations other than DRM's.
- **The kernel interface underneath is Linux's:**
  - NVK: 10 nouveau ioctls, one of them the NVIF object interface;
  - RADV: 11 amdgpu ioctls, through libdrm_amdgpu and directly;
  - both: the DRM core ioctls for sync objects (binary and timeline) and PRIME (dma-buf),
    `mmap()` of the DRM file descriptor to map buffers, and libdrm's device enumeration,
    which reads `/dev/dri` and Linux sysfs.
- **Three of those don't exist on RenkuOS today** ([R4](R4-renkuos-kernel.md)): `mmap()` of
  a device, the major/minor device numbers libdrm identifies nodes by, and positive
  `errno` values.
- **The WSI path needs little.** RenkuOS's `VK_RENKU_surface` back end already uses Mesa's
  CPU-image path. For a GPU driver, that path is the buffer blit. All it needs is a
  host-visible memory type that can be mapped, and a fence to wait on. dma-buf, sync files
  and DRM format modifiers are not involved.

Sources: mesa-26.3.1, libdrm-2.4.134 and linux-7.3, as pinned in
[SOURCES.md](../SOURCES.md) on 2026-12-03 and 2026-12-04. Everything here was read from
source; nothing was run.

## 1. Versions

| | Linux 7.3 offers | Mesa 26.3.1 needs |
|---|---|---|
| nouveau | 1.4.3 (`linux-7.3/drivers/gpu/drm/nouveau/nouveau_drv.h:11-13`) | at least 1.0.3 (`mesa-26.3.1/src/nouveau/winsys/nouveau_device.c:504`), and `VM_INIT` working ("Linux 6.6 or later", `src/nouveau/vulkan/nvkmd/nouveau/nvkmd_nouveau_pdev.c:75-79`). Features are gated up to 1.4.3 (`nouveau_device.c:603`, `:611`; `nvkmd_nouveau_pdev.c:105-108`). |
| amdgpu | 3.64 (`linux-7.3/drivers/gpu/drm/amd/amdgpu/amdgpu_drv.c:130-131`) | at least 3.59 (`src/amd/common/amd_family.h:16-17`, checked at `src/amd/common/ac_gpu_info.c:1503-1511`); 3.60 for one GFX12 feature (`ac_gpu_info.c:1198`); 3.65 only for user queues, which are off unless `AMD_USERQ` is set (`ac_gpu_info.c:1533-1541`) |

**Mesa's copies of the uapi headers** (`mesa-26.3.1/include/drm-uapi/`) differ from Linux 7.3's:

- `nouveau_drm.h` is identical;
- `amdgpu_drm.h` and `drm.h` are older subsets. Linux 7.3 adds ioctls Mesa does not use
  (`DRM_AMDGPU_GEM_LIST_HANDLES`, `DRM_AMDGPU_PROC_OPTIONS`, `DRM_IOCTL_SET_CLIENT_NAME`,
  `DRM_IOCTL_GEM_CHANGE_HANDLE`);
- `dma-buf.h` differs in 19 lines.

All four were compared with `diff`.

## 2. NVK

### 2.1 The layer: `nvkmd`

`mesa-26.3.1/src/nouveau/vulkan/nvkmd/nvkmd.h` defines five objects with an operations table each:

| Object | Operations | Lines |
|---|---|---|
| `nvkmd_pdev` | destroy, `get_vram_used`, `get_drm_primary_fd`, `create_dev` | `nvkmd.h:126-136` |
| `nvkmd_dev` | destroy, `get_gpu_timestamp`, `get_drm_fd`, `alloc_mem`, `alloc_tiled_mem`, `import_dma_buf`, `alloc_va`, `create_ctx` | `nvkmd.h:161-195` |
| `nvkmd_mem` | free, map, unmap, overmap, `sync_to_gpu`, `sync_from_gpu`, `export_dma_buf`, `log_handle` | `nvkmd.h:210-240` |
| `nvkmd_va` | free, `bind_mem`, unbind | `nvkmd.h:271-285` |
| `nvkmd_ctx` | destroy, wait, exec, bind, signal, flush, sync | `nvkmd.h:321-351` |

What the back end can do is declared in `nvkmd_info` (`nvkmd.h:117`). nouveau sets it at
`nvkmd_nouveau_pdev.c:99-109`: dma-buf, VRAM usage, tiled memory, fixed mapping, "overmap"
and compression.

The nouveau back end is `src/nouveau/vulkan/nvkmd/nouveau/` (1,336 lines) on top of
`src/nouveau/winsys/` (1,348 lines; counted with `wc -l`). NVK finds it through the runtime's
DRM enumeration (`nvk_instance.c:164` sets `try_create_for_drm`).

### 2.2 The ioctls

All are in Linux 7.3's `include/uapi/drm/nouveau_drm.h:499-517` (numbers) and `:565-582`
(ioctl definitions).

| Ioctl | Used for | Call sites (mesa-26.3.1/src/nouveau/) | Required? |
|---|---|---|---|
| `DRM_NOUVEAU_GETPARAM` | `PCI_DEVICE`, `EXEC_PUSH_MAX`, `VRAM_BAR_SIZE`, `GRAPH_UNITS`, `VRAM_USED`, `PTIMER_TIME`, `HAS_VMA_TILEMODE` | `winsys/nouveau_device.c:362`; the params at `:519`, `:555`, `:561`, `:564`, `:651`, `:666`, `:676` | `PCI_DEVICE` and `GRAPH_UNITS` are; the others have fallbacks |
| `DRM_NOUVEAU_NVIF` | nouveau's object interface: create the device object (`NV_DEVICE`), call its `INFO` method (chipset, VRAM size, names), list a channel's classes (`SCLASS`), create and delete engine objects in a channel | `winsys/nouveau_device.c:398`, `:425`; `winsys/nouveau_context.c:31`, `:56`, `:112` | yes |
| `DRM_NOUVEAU_VM_INIT` | reserve the kernel's part of the GPU address space (from 2^39 up to 2^40, `winsys/nouveau_device.h:18`, `nouveau_device.c:509-514`); success means `VM_BIND` exists | `nouveau_device.c:512` | yes: without it NVK refuses the device (`nvkmd_nouveau_pdev.c:75-79`) |
| `DRM_NOUVEAU_GET_ZCULL_INFO` | Z-cull buffer sizes | `nouveau_device.c:460` | no ("allowed to fail", `:527`) |
| `DRM_NOUVEAU_CHANNEL_ALLOC` / `_FREE` | a GPU channel per queue, on the graphics, copy or video engine | `winsys/nouveau_context.c:144`, `:225`; `:122` | yes |
| `DRM_NOUVEAU_GEM_NEW` | allocate a buffer in VRAM and/or GART, mappable, not shared, coherent, with a PTE kind and tile mode; returns a handle and an mmap offset | `winsys/nouveau_bo.c:126` (flags at `:100-122`) | yes |
| `DRM_NOUVEAU_GEM_INFO` | domain and size of an imported buffer | `nouveau_bo.c:192` | only for dma-buf import |
| `DRM_NOUVEAU_VM_BIND` | map and unmap buffers at GPU virtual addresses, with waits and signals on sync objects | `vulkan/nvkmd/nouveau/nvkmd_nouveau_va.c:106`; `nvkmd_nouveau_ctx.c:364` (queued binds) | yes |
| `DRM_NOUVEAU_EXEC` | submit push buffers on a channel, with sync object waits and signals; an empty one checks whether the channel is still alive | `nvkmd_nouveau_ctx.c:148`, `:275` | yes |
| `DRM_NOUVEAU_GEM_PUSHBUF`, `GEM_CPU_PREP` | wrapped in `nouveau_context.c:314` and `nouveau_bo.c:293` | none: `nouveau_ws_context_killed` and `nouveau_ws_bo_wait` have no callers in Mesa 26.3.1 (searched all of `src/`) | no |

`DRM_NOUVEAU_NVIF` is the hard one to provide outside Linux. It passes nouveau's own object
routing structures (`nvif_ioctl_v0` and the `NEW`, `MTHD`, `SCLASS` and `DEL` types). Any
kernel that offers it has to answer those for the device object and for each engine class
NVK asks for (`nouveau_context.c:37-80` lists the classes; `:83-113` creates an object).

### 2.3 Everything else NVK needs from the kernel

- **Device discovery:**
  - libdrm's `drmGetDevices2` (`mesa-26.3.1/src/vulkan/runtime/vk_instance.c:417`), then:
    - a render node: `nvkmd_nouveau_pdev.c:41`;
    - an NVIDIA PCI vendor ID: `:46`;
    - the kernel driver name "nouveau": `drm_fd_is_nouveau`, `:22-33`, and
      `nouveau_device.c:486-493`;
  - `stat()` of the render node for its `st_rdev` (`nvkmd_nouveau_pdev.c:81-88`);
  - `drmGetDeviceFromDevId` for the primary node (`:174`).
- **Mapping buffers:**
  - `mmap()` of the DRM file descriptor at the buffer's offset (`nvkmd_nouveau_mem.c:244`;
    `winsys/nouveau_bo.c:270`);
  - with `MAP_FIXED` when asked (`nvkmd_nouveau_mem.c:241-242`);
  - "overmapping" a mapping with an anonymous `PROT_NONE` one (`:271-273`).
- **dma-buf:** `drmPrimeHandleToFD` and `drmPrimeFDToHandle` (`nouveau_bo.c:299`, `:172`).
  NVK always declares dma-buf support (`nvkmd_nouveau_pdev.c:100`).
- **Sync objects:**
  - NVK's queues use DRM sync objects (`nvkmd_nouveau_pdev.c:132`), with binary and timeline
    waits and signals in `EXEC` and `VM_BIND` (`nvkmd_nouveau_ctx.c:34-35`);
  - the Vulkan runtime's syncobj code reaches the kernel through `util_sync_provider_drm`,
    set up by `vk_device_set_drm_fd` (`src/vulkan/runtime/vk_device.h:362-365`, called at
    `src/nouveau/vulkan/nvk_device.c:260`);
  - the nouveau context also calls `drmSyncobjCreate`, `drmSyncobjDestroy` and
    `drmSyncobjWait` directly (`nvkmd_nouveau_ctx.c:76`, `:108`, `:264`).

## 3. RADV

### 3.1 The layer: `ac_drm_*`

RADV's winsys (`mesa-26.3.1/src/amd/vulkan/winsys/amdgpu/`) and the shared GPU-info code
(`src/amd/common/ac_gpu_info.c`) reach the kernel only through the `ac_drm_*` functions:

- they are declared in `src/amd/common/ac_linux_drm.h` and implemented in
  `ac_linux_drm.c` (1,129 lines);
- outside them RADV calls only these:
  - `open()` and `drmGetVersion` (`radv_physical_device.c:2612`, `:2617`), checking the driver
    name is "amdgpu" (`:2625`);
  - `drmGetDeviceFromDevId` (`radv_device.c:1355`);
  - `drmGetCap(DRM_CAP_ADDFB2_MODIFIERS)` (`ac_gpu_info.c:65`).

  Found by searching `src/amd/vulkan` and `ac_gpu_info.c` for libdrm, `ioctl`, `mmap` and
  `open` calls.

`ac_drm_device` holds either a libdrm_amdgpu device or a virtio one, plus a sync provider
(`ac_linux_drm.c:21-31`), and each function branches on `is_virtio`. So Mesa already builds
`ac_drm_*` over two transports:

- the amdgpu ioctls;
- the amdgpu "native context" protocol of virtio-gpu (`src/amd/common/virtio/`, 1,075
  lines). This protocol also runs over a Unix socket to virglrenderer's vtest server, the
  "vpipe" mode (`radv_physical_device.c:2628-2629`; `src/virtio/vdrm/vdrm_vpipe.c:563-580`).

**idumych's RenkuOS branch replaces the same layer.** `idumych-mesa-renku/src/amd/common/haiku/`
implements `ac_drm_*` over the radeon_hd render node, in 2,182 lines. Its header:

- says which functions come from Mesa's file (`ac_haiku_drm.c:1-17`);
- says that what the render node can't answer is hard-coded per chip;
- carries its own `util_sync_provider` (`ac_haiku_drm_cs.c:168-350`).

That branch builds radeonsi. Whether RADV builds and runs on it was not tried.

### 3.2 What RADV calls, and the ioctls under it

Call sites are the first in `mesa-26.3.1/src/amd/`; ioctls are numbered in
`linux-7.3/include/uapi/drm/amdgpu_drm.h:41-61`.

| `ac_drm_*` call | Kernel call underneath | First call site |
|---|---|---|
| `device_initialize` | libdrm `amdgpu_device_initialize`: `drmGetVersion` (major must be 3), `INFO(ACCEL_WORKING)`, then GPU-info queries (`libdrm-2.4.134/amdgpu/amdgpu_device.c:242-280`) | `vulkan/winsys/amdgpu/radv_amdgpu_winsys.c:231` |
| `query_info`, `query_gpu_info`, `query_hw_ip_info`, `query_hw_ip_count`, `query_firmware_version`, `query_heap_info`, `query_sensor_info`, `read_mm_registers`, `query_uq_fw_area_info`, `query_video_caps_info`, `query_gpuvm_fault_info` | `DRM_AMDGPU_INFO` with `AMDGPU_INFO_*` (`ac_linux_drm.c:552-850`) | `common/ac_gpu_info.c:1520-1785`; `radv_amdgpu_winsys.c:40-81` |
| `query_pci_bus_info` | libdrm `drmGetDevice2` (`ac_linux_drm.c:1103`) | `ac_gpu_info.c:1497` |
| `get_marketing_name` | libdrm reads the `amdgpu.ids` file (`libdrm-2.4.134/data/amdgpu.ids`) | `ac_gpu_info.c:1626` |
| `bo_alloc` | `DRM_AMDGPU_GEM_CREATE` (`libdrm-2.4.134/amdgpu/amdgpu_bo.c:89`) | `radv_amdgpu_bo.c:636` |
| `bo_cpu_map` / `cpu_unmap` | `DRM_AMDGPU_GEM_MMAP`, then `mmap()` of the DRM fd (`amdgpu_bo.c:456-464`) | `radv_amdgpu_bo.c:733`, `:772` |
| `bo_export` / `bo_import` | PRIME (`drmPrimeHandleToFD`, `drmPrimeFDToHandle`), or GEM flink/open names (`amdgpu_bo.c:197-210`, `:327`) | `radv_amdgpu_bo.c:647`, `:903` |
| `create_bo_from_user_mem` | `DRM_AMDGPU_GEM_USERPTR` (`amdgpu_bo.c:590`) | `radv_amdgpu_bo.c:822` (`VK_EXT_external_memory_host`) |
| `bo_set_metadata`, `bo_query_info` | `DRM_AMDGPU_GEM_METADATA`, `GEM_OP` (`ac_linux_drm.c:103-200`) | `radv_amdgpu_bo.c:1156`, `:913` |
| `bo_wait_for_idle` | `DRM_AMDGPU_GEM_WAIT_IDLE` (`ac_linux_drm.c:200`) | `radv_amdgpu_bo.c:1305` |
| `bo_va_op_raw`, `bo_va_op_raw2` | `DRM_AMDGPU_GEM_VA`: map, unmap, replace and clear, with page flags and PRT (sparse) pages (`ac_linux_drm.c:235-290`) | `radv_amdgpu_bo.c:65`, `:77` |
| `va_range_alloc` / `free` / `query` | none: libdrm_amdgpu's own address-space allocator (`libdrm-2.4.134/amdgpu/amdgpu_vamgr.c:223`) | `radv_amdgpu_bo.c:477`, `:363` |
| `cs_ctx_create2`, `cs_ctx_free`, `cs_ctx_stable_pstate`, `cs_query_reset_state2` | `DRM_AMDGPU_CTX` (`ac_linux_drm.c:295-400`) | `radv_amdgpu_cs.c:1551`, `:1574`, `:1664` |
| `cs_submit_raw2` | `DRM_AMDGPU_CS` (`ac_linux_drm.c:539`). RADV's chunks: IB, fence, BO handles, syncobj in and out, timeline wait and signal (`radv_amdgpu_cs.c:1778-1855`) | `radv_amdgpu_cs.c:1872` |
| `cs_query_fence_status` | `DRM_AMDGPU_WAIT_CS` (`ac_linux_drm.c:417`) | `radv_amdgpu_cs.c:1614` |
| `vm_reserve_vmid` / `unreserve_vmid` | `DRM_AMDGPU_VM` (`ac_linux_drm.c:853-880`) | `radv_amdgpu_winsys.c:211`, `:218` |
| `cs_create_syncobj2`, `cs_destroy_syncobj`, `cs_syncobj_wait`, `_timeline_wait`, `_query2`, `_transfer`, `_import_sync_file`, `_export_sync_file`, `_export_sync_file2` | the sync provider (`ac_linux_drm.c:446-515`): for amdgpu, `util_sync_provider_drm`, i.e. the DRM syncobj ioctls | `radv_amdgpu_cs.c:1194-1602`; `radv_amdgpu_winsys.c:265` |

**Memory RADV asks for:**

- domains VRAM, GTT, GDS and OA (`radv_amdgpu_bo.c:573-599`);
- flags `CPU_ACCESS_REQUIRED`, `NO_CPU_ACCESS`, `CPU_GTT_USWC`, `EXPLICIT_SYNC`,
  `VM_ALWAYS_VALID`, `DISCARDABLE`, `GFX` and `ENCRYPTED` (`radv_amdgpu_bo.c:602-633`).

RADV does not use the user-queue calls (`create_userqueue`, `userq_signal`, `userq_wait`):
none appear in `src/amd/vulkan`.

### 3.3 What RADV checks before it accepts a device

These are in `ac_gpu_info.c:1473-1560`:

- the PCI bus info must be readable;
- the DRM major version is 3, with the minor version at least 3.59;
- the sync provider has a `wait`. "syncobj support is missing but is required"
  (`:1513-1516`);
- `AMDGPU_INFO_DEV_INFO`, the hardware IP info per engine, and the firmware versions must be
  answered.

## 4. Shared by both

### 4.1 Sync objects: `util_sync_provider`

The table is in `mesa-26.3.1/src/util/u_sync_provider.h:15-38`. Its operations are create,
destroy, handle/fd conversion, sync-file import/export, wait, reset, signal, timeline signal,
timeline wait, query, transfer, finalize and clone.

- **The DRM implementation** (`src/util/u_sync_provider.c`, 149 lines) maps each operation
  to libdrm's `drmSyncobj*` (`:25-103`). It offers timeline operations only if
  `DRM_CAP_SYNCOBJ_TIMELINE` is set (`:141-146`).
- **Other implementations already in Mesa** (found by searching for
  `struct util_sync_provider`):
  - virtio: `src/virtio/vdrm/vdrm_vpipe.c`, `src/amd/common/virtio/amdgpu_virtio_device.c`;
  - Venus: `src/virtio/vulkan/vn_renderer_sim_syncobj.c`;
  - idumych's RenkuOS one, outside Mesa (§3.1).
- **What the Vulkan runtime builds on it** (`src/vulkan/runtime/vk_drm_syncobj.c:690-715`):
  - CPU waits, wait-any and timelines, if the provider has them;
  - sync files (`:212-263`) for external semaphores and fences.

DRM core ioctls behind it: `linux-7.3/include/uapi/drm/drm.h:1260-1276`, with
`DRM_CAP_SYNCOBJ` and `DRM_CAP_SYNCOBJ_TIMELINE` at `:782` and `:789`.

### 4.2 libdrm

Both drivers link libdrm, for device enumeration, version and capability queries, PRIME and
sync objects. RADV also uses libdrm_amdgpu (§3.2). libdrm 2.4.134's device code is
OS-specific:

- **`drmGetDevices2`** (`libdrm-2.4.134/xf86drm.c:4843`) reads `/dev/dri` (`DRM_DIR_NAME`,
  `xf86drm.h:85`). It identifies a node by the major and minor numbers in its `st_rdev`: the
  DRM major is 226 on Linux (`xf86drm.c:85-101` lists one per OS), and the minor range gives
  the node type (`drmGetMinorType`, `:1031`).
- **The bus type and PCI IDs** come from sysfs on Linux (`drmParseSubsystemType`,
  `:3621-3648`; `drmParsePciBusInfo`, `:3725`). The BSDs have their own branches.
- **There is no Haiku or RenkuOS branch.** `__HAIKU__` appears nowhere in libdrm. Without
  one, the unsupported-OS branch returns `-EINVAL` (`:3644-3646`).

RenkuOSPorts' Mesa recipe builds only llvmpipe and lavapipe, and has no libdrm dependency
(`renkuosports/sys-libs/mesa/mesa-26.3.1.recipe:111-114`).

### 4.3 The ioctl calling convention

Mesa's inline ioctl helpers (`mesa-26.3.1/src/util/os_drm.h`) and libdrm's return `-errno` on
failure, and the drivers test for particular values (`-ENODEV` for a lost device at
`nvkmd_nouveau_ctx.c:150-152`; `-ENOSPC` at `:70`).

RenkuOS's `errno` values are negative ([R4](R4-renkuos-kernel.md) §9). idumych's layer turns
them back into Mesa's convention for that reason (`idumych-mesa-renku/src/amd/common/haiku/ac_haiku_drm.c:42-52`).

## 5. What the WSI path needs (for R6)

RenkuOSPorts' `VK_RENKU_surface` back end uses Mesa's CPU-image swapchain:

- `cpu_params.base.image_type = WSI_IMAGE_TYPE_CPU`
  (`renkuosports/sys-libs/mesa/patches/mesa-26.3.1.patchset:1456-1461`);
- its header comment says "a GPU driver blits into a host buffer" (`:854-857`).

In Mesa 26.3.1 that is already the buffer-blit path:

- a CPU image gets a buffer blit unless the device asks for linear images (`wants_linear`)
  or `WSI_DEBUG` forces it (`src/vulkan/wsi/wsi_common.c:3599-3609`, used at `:404-409`);
- with a blit, the image lives in device memory, and the GPU copies it into a linear
  `VkBuffer` in a host-visible memory type (`wsi_configure_cpu_image`, `:3612-3640`;
  `wsi_configure_buffer_image`, `:3472-3503`; `wsi_create_buffer_blit_context`, `:3093-3140`).

So, for NVK and RADV, the WSI needs from the kernel only what any host-visible
`vkMapMemory` needs:

- a GTT/GART buffer the GPU can write;
- that buffer mapped into the process;
- a fence to know when the copy is done.

It does not need dma-buf, sync files or `DRM_CAP_ADDFB2_MODIFIERS`. Those are used only by the
DRM image path (`wsi_common_drm.c:54`, `:76`, `:507-532`), and only by the DRM-based
platforms (X11 DRI3, Wayland, KMS).

This corrects §2 of the research plan. That section says a GPU driver needs the buffer-blit
path "instead" of `wsi_configure_cpu_image`. In Mesa 26.3.1 the CPU-image path *is* the
buffer-blit path for a GPU driver, so the RenkuOS back end may need no change for it. That is
untested; R6 checks it.

**Correction (2026-12-04, [R6](R6-presenting.md)):** it does need changes. The common code
waits for the copy's fence only for software drivers, so the back end must wait itself; the
copy's memory should be host-cached; and RADV copies on an SDMA queue (R6 §2).

## 6. What this means for U1 and U2 (research plan §3)

These are observations for R5 and R7, not a recommendation.

- **U1 (Linux's interfaces).** A RenkuOS kernel would have to provide:
  - the nouveau ioctls, including NVIF's object protocol, and the amdgpu ioctls;
  - the DRM syncobj and PRIME ioctls;
  - `mmap()` of a device at a buffer offset;
  - device numbers libdrm can classify.

  libdrm would also need a RenkuOS branch for enumeration (§4.2).
- **U2 (RenkuOS's own interfaces).** The seams where a back end goes already exist:
  - `nvkmd` for NVK;
  - `ac_drm_*` for RADV, with a working RenkuOS example (idumych's) and Mesa's own virtio one;
  - `util_sync_provider` for sync objects.

  A U2 back end is a new file set at each seam rather than changes throughout the drivers.
  Device enumeration is the one place that goes through libdrm in both drivers
  (`vk_instance.c:417`). A driver can replace it with its own `enumerate` hook
  (`vk_instance.c:447-448`); neither driver sets one today.

## 7. Not verified

- Whether RADV builds or runs on idumych's `ac_drm_*` layer. Not tried, and that layer
  covers GFX8 only.
- Which `nvkmd_info` features NVK needs for the conformance it advertises on Ada. Not
  traced.
- Run-time behaviour: which ioctls are hot, and their sizes. Nothing was traced on Linux.
- The virtio and vpipe transports were read only far enough to establish that they exist.
  virglrenderer, the server side, is not a pinned source. Add it if R5 looks at that route.

## Licences of the sources drawn on

- **Mesa:** MIT for the files cited. Most carry `SPDX-License-Identifier: MIT` or the MIT
  text; the NVK winsys files have no header, and Mesa's default is MIT
  (`mesa-26.3.1/docs/license.rst:31-34`).
- **libdrm:** the MIT permission notice (`xf86drm.c`, `amdgpu/amdgpu_bo.c` headers).
- **Linux uapi headers:**
  - `drm.h` is MIT (SPDX);
  - `nouveau_drm.h` and `amdgpu_drm.h` carry the MIT permission notice;
  - `linux/dma-buf.h` is GPL-2.0 WITH Linux-syscall-note.
- **idumych's Mesa branch:** MIT (`ac_haiku_drm.c:3`).
- **RenkuOSPorts' Mesa patches:** not read for their licence here (R6).
