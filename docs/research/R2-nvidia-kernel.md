# R2. NVIDIA, the kernel side

**Question** (research plan §4, R2): can NVIDIA's open kernel modules (the "RM") run on
RenkuOS behind an OS-interface layer of our own, and can NVK reach them through a new `nvkmd`
back end? Also: the firmware it needs, a GSP client of our own as the alternative, and what
Nova, FreeBSD and OpenBSD do.

**Status: first pass, 2026-12-04.** Written for the user's preferred option, K2 with U2. No
driver code. One build was run (§1.2); nothing ran on a GPU.

Sources: `open-gpu-kernel-modules-620.85.02` (called *ogkm* below), `linux-7.3`,
`linux-firmware-20261124`, `mesa-26.3.1`, `renkuos-source`, `openbsd-src`, `freebsd-ports`,
as pinned in [SOURCES.md](../SOURCES.md).

## 0. Answers in short

- **The RM builds without Linux.** Its OS-agnostic part, `nv-kernel.o`, is built by its own
  Makefile with no Linux headers, and built cleanly here (§1.2). Linux code only enters
  through the `kernel-open/` layer, which links that object into `nvidia.ko`.
- **The OS boundary is 437 functions:** 169 `os_*` and 131 `nv_*` calls, and the rest for
  crypto, NVLink, NVSwitch and retpolines (§2.1). Many of them serve hardware or features an
  RTX 4060 doesn't have. Which of them can be stubs has not been worked out.
- **The RM's client interface covers what NVK needs** (§3): devices, memory, GPU virtual
  memory with fixed addresses and sparse ranges, channels and engine classes, user-mode
  submission through a doorbell, and 64-bit semaphores with CPU waiters. NVK would need a new
  back end. The work is the back end itself, not missing kernel features.
- **Two firmware files from NVIDIA's 620.85.02 driver package are required**, and neither is
  in linux-firmware (§4).
- **The size doesn't fit RenkuOS/Source's pull request rules** (§5). The RM is about two
  million lines; RenkuOS/Source calls 400 changed lines routine. How it would be delivered is a
  question for R7.

## 1. What the RM is

### 1.1 Layout and size

ogkm splits each module into an OS-agnostic part under `src/` and a Linux layer under
`kernel-open/` (`README.md:155-164`). Line counts (`find … -name '*.[ch]' | xargs cat | wc -l`;
`.cpp` included where present):

| Part | Lines | What |
|---|---|---|
| `src/nvidia` | 1,589,607 | the RM: `nv-kernel.o`, 1,120 source files (`src/nvidia/srcs.mk`) |
| `src/common` | 498,179 | shared code, SDK headers, uproc, libspdm, mbedTLS, NVLink, NVSwitch |
| `src/nvidia-modeset` | 110,109 | display (NVKMS), not needed for rendering |
| `kernel-open` (all modules) | 249,785 | the Linux layer; `nvidia-uvm` alone is 155,618 |
| `kernel-open/nvidia` (Kbuild list) | 43,525 | the Linux layer of `nvidia.ko` (`nvidia/nvidia-sources.Kbuild`) |

- **The largest files of `nvidia.ko`'s Linux layer** are `nv.c` (6,767), `os-interface.c`
  (3,698), `linux_nvswitch.c` (2,817), `nv-pci.c` (2,707) and `nv-dmabuf.c` (2,018).
- **Some of the layer serves other hardware or features:** Tegra and SoC files
  (`nv-platform.c`, `nv-tegra-clk.c`, `nv-dsi-parse-panel-props.c`, `nv-imp.c`,
  `nv-gpio.c`, `nv-ipc-soc.c`), NVSwitch, procfs and P2P. Which files a port of a discrete
  GeForce actually needs is not settled (§7).

### 1.2 It builds without Linux

`src/nvidia/Makefile` builds `nv-kernel.o` from `srcs.mk` alone (`:2`, `:11`, `:20`):

- **The include paths are all inside ogkm** (`:28-58`, `:67-68`).
- **It is freestanding kernel code:** `-ffreestanding` (`:76`), `-mcmodel=kernel` and
  `-mno-red-zone` on x86_64 (`:80-86`), `-fno-pic` (`:104`), `-DNVRM` (`:108`).
- **The top-level Makefile hands it to the Linux build as a binary object,**
  `kernel-open/nvidia/nv-kernel.o_binary` (`Makefile:14`, `:36`, `:58`), which
  `kernel-open/nvidia/nvidia.Kbuild` links into `nvidia.ko` (`:19-26`).

**Build run (2026-12-04):**

- **Set-up:** a copy of ogkm's `src/` and top-level make files in a scratch directory, on a
  Linux x86_64 build host with Debian GCC 14.2.0. `make -C src/nvidia -j20`, run once.
- **Result:** exit 0 in 15.6 s, with no warning in the log.
  - Output: `_out/Linux_x86_64/nv-kernel.o`, 19.7 MB. `size` gives 14,346,833 bytes of text
    and 11,694 global symbols.
  - The directory is named after the build host (`Linux_x86_64`). No Linux header was used.
- **Not run:** a build with RenkuOS's cross compiler, and linking the object into a RenkuOS
  kernel add-on.

**RenkuOS's kernel uses the same x86_64 code model.** Its add-ons are built with `-fno-pic
-mcmodel=kernel` and `-mno-red-zone`
(`renkuos-source/build/jam/ArchitectureRules:446-455`, the x86_64 case).

### 1.3 Other operating systems in the RM

- **The RM's OS layer lives in `src/nvidia/arch/nvalloc/unix/`,** and is shared by
  NVIDIA's Unix ports. `cpuopsys.h` defines `NV_BSD` for FreeBSD and `NV_SUNOS` for Solaris
  (`src/common/sdk/nvidia/inc/cpuopsys.h:77-89`).
- **FreeBSD's NVIDIA support is NVIDIA's own closed FreeBSD driver** at the same version
  (`freebsd-ports/x11/nvidia-kmod/pkg-descr:1`, `x11/nvidia-driver/Makefile.version:4`;
  research plan §4, R0). The open modules support x86_64 and aarch64 Linux only
  (`README.md:29`).
- **The RM itself reports "open RM" through the OS layer** (`os_get_is_openrm`,
  `kernel-open/nvidia/os-interface.c:1569-1576`).

## 2. What the RM needs of the kernel

### 2.1 The boundary, measured

`nm -u nv-kernel.o` lists **437 undefined symbols**. Grouped by prefix:

| Group | Count | Defined in the Linux layer by | Notes |
|---|---|---|---|
| `os_*` | 169 | `kernel-open/nvidia/os-interface.c` and others | declared in `kernel-open/common/inc/os-interface.h` (336 lines) |
| `nv_*`, `nvidia_caps_root` | 132 | `nv.c`, `nv-acpi.c`, `nv-dma.c`, `nv-vm.c`, `nv-mmap.c`, … | declared in `kernel-open/common/inc/nv.h` |
| `libspdm_*` | 70 | `kernel-open/nvidia/libspdm_*.c` | crypto for SPDM, over Linux's crypto API |
| `nvswitch_os_*` | 35 | `linux_nvswitch.c` | NVSwitch |
| `nvlink_*` | 17 | `nvlink_linux.c` | NVLink |
| `__x86_indirect_thunk_*` | 12 | the Linux kernel | retpolines, from `-mindirect-branch=thunk-extern` (`src/nvidia/Makefile:201`) |
| `out_string` | 1 | the Linux layer | |

In the other direction, the Linux layer calls **172 `rm_*` entry points** and a few others,
listed in `src/nvidia/exports_link_command.txt` (217 lines). For example `rm_init_rm`,
`rm_ioctl`, `rm_isr` and `rm_perform_version_check`.

The `os_*` and `nv_*` calls fall into these areas (names from the `nm` list):

- **Memory:**
  - `os_alloc_mem`/`os_free_mem`, `os_alloc_pages_node`, `nv_alloc_pages`;
  - kernel mappings: `os_map_kernel_space`, `nv_alloc_kernel_mapping`;
  - user mappings: `nv_alloc_user_mapping`;
  - pinning user pages: `os_lock_user_pages`;
  - DMA mapping: `nv_dma_map_alloc`, `nv_dma_map_mmio`, `nv_dma_map_peer`;
  - copies from and to user memory: `os_memcpy_from_user`, `os_memcpy_to_user`.
- **Locks and waiting:**
  - spinlocks, mutexes, semaphores and read-write locks: `os_*_spinlock`, `os_*_mutex`,
    `os_*_semaphore`, `os_*_rwlock`, each with `cond_` variants;
  - wait queues: `os_alloc_wait_queue`, `os_wait_*`, `os_wake_up`.
- **Time and deferred work:**
  - delays and clocks: `os_delay`, `os_delay_us`, `os_get_monotonic_time_ns`;
  - timers: `nv_start_rc_timer`, `nv_create_nano_timer` and the other nano-timer calls;
  - work queues: `os_queue_work_item`, `os_flush_work_queue`.
- **PCI and I/O:**
  - PCI configuration space: `os_pci_read_*`/`write_*`;
  - port I/O: `os_io_read_*`/`write_*`;
  - `os_enable_pci_req_atomics`;
  - interrupt context: `nv_get_current_irq_type`.
- **Firmware:** `nv_get_firmware` and `nv_put_firmware`. On Linux these are
  `request_firmware` (`kernel-open/nvidia/nv.c:4310-4323`).
- **Events to user space:** `nv_post_event`, `nv_get_event`. They are read through `poll()` on
  the device file (`nv.c:264`, `nvidia_poll` at `:2466`).
- **Files and processes:**
  - the caller's credentials and process: `os_get_euid`, `os_get_current_process`,
    `os_is_administrator`;
  - file access: `os_read_file`, `os_write_file`, `os_close_file`,
    `os_allocate_temporary_file`;
  - file-descriptor lookups: `nv_get_file_private`.
- **Platform:**
  - ACPI: `nv_acpi_*`, 10 calls;
  - SMBIOS: `os_get_smbios_header`;
  - EFI: `os_is_efi_enabled`;
  - console handover: `os_disable_console_access`.
- **Features a GeForce on RenkuOS is unlikely to use:**
  - confidential computing: `os_cc_*`;
  - cgroups: `os_cgroup_*`, `os_dmem_cgroup_*`;
  - IMEX: `os_imex_*`;
  - NUMA onlining of GPU memory: `os_numa_*`;
  - vGPU: `os_call_vgpu_vfio`, `os_inject_vgx_msi`;
  - Tegra: `nv_tegra_*`, `os_get_tegra_platform`;
  - dma-buf: `nv_dma_import_dma_buf`;
  - I2C: `nv_i2c_*`.

  This grouping is by name. Whether each of these is reached on an RTX 4060 has not been
  checked.

### 2.2 Against RenkuOS's kernel (R4)

| The RM needs | RenkuOS offers (R4) | Gap |
|---|---|---|
| PCI config, BARs, MSI | PCI module, MSI and MSI-X (R4 §1) | none known. Resizable BAR: none in RenkuOS (R4 §1); the RM's need for it not read |
| pages, contiguous memory, kernel mappings | areas, physical allocation, `map_physical_memory` (R4 §2) | none known |
| DMA addresses (`nv_dma_map_*`) | no IOMMU, so a DMA address is the physical address (R4 §2) | simpler than Linux |
| user mappings of GPU memory: `NV_ESC_RM_MAP_MEMORY`, then `mmap()` of the device file (`src/nvidia/arch/nvalloc/unix/src/escape.c:583-616`; `kernel-open/nvidia/nv-mmap.c:647`; `nv.c:269`) | no mmap hook for devices (R4 §3); radeon_hd maps into the team from an ioctl (R4 §3) | **needs a different design:** the OS layer maps into the calling team during the ioctl, as radeon_hd does |
| `poll()` on the device for events (`nv.c:264`) | `select`/`deselect` hooks (R4 §3) | to be written in the OS layer |
| spinlocks, mutexes, semaphores, wait queues, timers, work items | spinlocks, mutexes, semaphores, condition variables, timers, DPC queues (R4 §5) | none known |
| `request_firmware` | none: each driver reads its files (R4 §6) | small: read `data/firmware/nvidia/<version>/` |
| `__x86_indirect_thunk_*` | not exported by RenkuOS's kernel (searched `src/system/kernel`) | provide them, or build without `thunk-extern` |
| user copies | `user_memcpy` (R4 §9) | none |
| ACPI | RenkuOS's ACPI module (not read for R2) | not checked |

## 3. The RM's client interface, as a target for NVK

### 3.1 How a client talks to the RM

- **The client interface is a set of ioctl escapes on the device file**
  (`src/nvidia/arch/nvalloc/unix/include/nv_escape.h:31-53`). The main ones:
  - `NV_ESC_RM_ALLOC` (0x2B), `NV_ESC_RM_CONTROL` (0x2A) and `NV_ESC_RM_FREE` (0x29), which
    create, control and free objects of a class;
  - `NV_ESC_RM_MAP_MEMORY` (0x4E), which maps memory for the CPU;
  - `NV_ESC_RM_MAP_MEMORY_DMA` (0x57) and `NV_ESC_RM_UNMAP_MEMORY_DMA` (0x58), which map
    memory at a GPU virtual address.
- **The parameter blocks** are `NVOS21_PARAMETERS` and `NVOS64_PARAMETERS` for alloc,
  `NVOS54_PARAMETERS` for control, `NVOS00_PARAMETERS` for free, `NVOS33_PARAMETERS` for
  CPU maps and `NVOS46_PARAMETERS` for GPU maps (`src/common/sdk/nvidia/inc/nvos.h:168`,
  `:480`, `:497`, `:1867`, `:2197`, `:2252`).
- **The classes and controls have one header each,** in `src/common/sdk/nvidia/inc/class/`
  (308 files) and `ctrl/` (77 entries).
- **The interface is tied to the driver release.** A client must first pass
  `NV_ESC_CHECK_VERSION_STR` (`kernel-open/nvidia/nv.c:2869`). The check
  (`src/nvidia/arch/nvalloc/unix/src/osapi.c:1220-1300`) has two modes:
  - strict: the version strings must match exactly;
  - relaxed: they must match up to the first `.` (`:1264-1265`), so only the release branch,
    such as 620, has to match.

  So the RM's own interface is not promised to stay the same between branches. A RenkuOS
  `nvkmd` back end would move with each RM branch it targets (§7).

### 3.2 NVK's `nvkmd` operations, mapped to the RM

NVK's operations are listed in R1 §2.1 (`mesa-26.3.1/src/nouveau/vulkan/nvkmd/nvkmd.h`).
The RM classes and controls that cover each are below. All header paths are under
`src/common/sdk/nvidia/inc/`.

| `nvkmd` operation | RM objects and calls |
|---|---|
| open the device (`pdev`, `create_dev`) | version check (§3.1); `NV01_ROOT` (`class/cl0000.h:42`), `NV01_DEVICE_0` (`class/cl0080.h:36`), `NV20_SUBDEVICE_0` (`class/cl2080.h:36`) |
| device information (chipset, classes, VRAM, GPC and TPC counts) | `NV2080_CTRL_CMD_GPU_GET_INFO_V2` (`ctrl/ctrl2080/ctrl2080gpu.h:305`), `NV0080_CTRL_CMD_GPU_GET_CLASSLIST_V2` (`ctrl/ctrl0080/ctrl0080gpu.h:506`), `NV2080_CTRL_CMD_FB_GET_INFO_V2` (`ctrl/ctrl2080/ctrl2080fb.h:490`), `NV2080_CTRL_CMD_GR_GET_INFO` (`ctrl/ctrl2080/ctrl2080gr.h:406`) |
| `get_gpu_timestamp` | `NV2080_CTRL_CMD_TIMER_GET_TIME` (`ctrl/ctrl2080/ctrl2080tmr.h:101`) |
| `alloc_mem`, `alloc_tiled_mem` | `NV01_MEMORY_LOCAL_USER` for VRAM (`class/cl0040.h:34`), `NV01_MEMORY_SYSTEM` (`class/cl003e.h:33`); compression through `NVOS32_ATTR_COMPR` (`nvos.h:994`) |
| `mem` map and unmap | `NV_ESC_RM_MAP_MEMORY` / `UNMAP_MEMORY`. On Linux the address comes from `mmap()` of the device file; RenkuOS needs the ioctl to map (§2.2) |
| `alloc_va` | an address space `FERMI_VASPACE_A` (`class/cl90f1.h:33`); ranges as `NV50_MEMORY_VIRTUAL` (`class/cl50a0.h:32`), with `NVOS32_ALLOC_FLAGS_VIRTUAL` and `_SPARSE` (`nvos.h:1482`, `:1490`) |
| `va` `bind_mem`, unbind | `NV_ESC_RM_MAP_MEMORY_DMA` / `UNMAP_MEMORY_DMA` with `NVOS46_FLAGS_DMA_OFFSET_FIXED` (`nvos.h:2108`) and a PTE kind (`NVOS46_FLAGS_PAGE_KIND`, `:2001`) |
| `create_ctx` (a queue) | a channel group `KEPLER_CHANNEL_GROUP_A` (`class/cla06c.h:33`), a channel `AMPERE_CHANNEL_GPFIFO_A` (`class/clc56f.h:43`), engine objects `ADA_A` (`class/clc997.h:32`), `ADA_COMPUTE_A` (`class/clc9c0.h:27`), `AMPERE_DMA_COPY_B` (`class/clc7b5.h:33`); `NVA06C_CTRL_CMD_GPFIFO_SCHEDULE` (`ctrl/ctrla06c.h:97`) |
| `exec` | **no kernel call.** The client writes GPFIFO entries, then writes the channel's work-submit token (`NVC36F_CTRL_CMD_GPFIFO_GET_WORK_SUBMIT_TOKEN`, `ctrl/ctrlc36f.h:79`) to the doorbell of a mapped `VOLTA_USERMODE_A` object (`class/clc361.h:27`; `NVC361_NOTIFY_CHANNEL_PENDING`, `:33`) |
| `wait`, `signal`, sync objects | `NV_SEMAPHORE_SURFACE` (`class/cl00da.h:42`): "a circular 32-bit or monotonic 64-bit incrementing semaphore primitive and associated event delivery" (`:36-40`). Controls: `BIND_CHANNEL`, `REGISTER_WAITER`, `SET_VALUE` (`ctrl/ctrl00da.h:122`, `:203`, `:219`). CPU waiters get an `NV01_EVENT_OS_EVENT` (`nvos.h:397`) |
| channel errors | an error notifier per channel (`src/nvidia/src/kernel/rmapi/nv_gpu_ops.c:343-344`) |
| `import_dma_buf`, `export_dma_buf` | the RM shares its own objects between files (`NV_ESC_RM_EXPORT_OBJECT_TO_FD`, 0x5C; `IMPORT_…`, 0x5D). That is not dma-buf. Not needed for the WSI path (R1 §5) |

- **There is an open example of the channel sequence.** The RM allocates channels for UVM
  in `nv_gpu_ops.c`:
  - `channelAllocate` at `:5907`;
  - the user-mode class at `:5719`;
  - the work-submit token at `:5783-5803`.

  UVM rings the doorbell with that token (`kernel-open/nvidia-uvm/uvm_channel.c:1164`). Both
  are MIT.
- **Mesa supports drivers without DRM, for both of NVK's DRM dependencies:**
  - **Finding devices:** `vk_instance` has an `enumerate` callback for drivers that don't use
    DRM (`src/vulkan/runtime/vk_instance.h:150-158`). Lavapipe, v3dv, pvr and dzn set it (for
    example `src/gallium/frontends/lavapipe/lvp_device.c:1636`,
    `src/microsoft/vulkan/dzn_device.c:1851`).
  - **Sync objects:** a driver can declare its own `vk_sync` types with timeline and CPU-wait
    features (`src/vulkan/runtime/vk_sync.h:78`, `:98`), as dzn does
    (`dzn_device.c:1148-1150`). NVK's queues use DRM sync objects today (R1 §2.3).

  These are the two places outside `nvkmd` that the new back end touches.
- **This mapping is from headers only.** NVIDIA's user-space driver, which uses this
  interface, is closed. No open program has been read that drives the 3D class through the
  RM from user space. The sequences in UVM are kernel-side and use copy engines only.

## 4. Firmware

- **The RM loads two required files and one optional file**
  (`src/nvidia/arch/nvalloc/unix/src/osinit.c:2001-2031`):
  - `gsp_ga10x.bin`, the GSP-RM firmware;
  - `ucodes_ga10x.bin`.

  Without both, it fails with "No firmware image found" (`:2014-2018`). `gsp_log_ga10x.bin`
  is optional, used only for firmware logs (`:2020-2031`).
- **AD10x uses the GA10x files** (`kernel-open/common/inc/nv-firmware.h:103-113`). They are
  looked up as `nvidia/620.85.02/<name>.bin` (`kernel-open/nvidia/nv.c:27`).
- **The version must match:** the RM checks the version in the GSP image's `.fwversion`
  section against its own (`src/nvidia/src/kernel/gpu/gsp/kernel_gsp.c:7593-7594`). The README
  says the same (`README.md:18-20`).
- **linux-firmware does not have them:**
  - it has GSP images 535.113.01 and 570.144 only, both "from NVIDIA-Linux-x86_64-….run"
    (`linux-firmware-20261124/WHENCE:6428`, `:6463`);
  - the AD107 directory is a link to AD102 (`WHENCE:6479`);
  - there are no `ucodes_*` files.

  The 620.85.02 files come from NVIDIA's driver package for that version. The package is in
  SOURCES.md's downloads since 2026-12-04 (its SHA-256 matches NVIDIA's), but it has not been
  unpacked or read yet.
- **Size:** the 570.144 GSP image is 63,571,696 bytes (`nvidia/ga102/gsp/gsp-570.144.bin`).
  The 620.85.02 image's size is not known.
- **Licence of the linux-firmware NVIDIA files:** "Redistributable. See LICENCE.nvidia"
  (`WHENCE:6486-6487`). `LICENSES/LICENCE.nvidia` allows:
  - use on several computers, for the customer's own use (`:36-41`);
  - copying and redistribution "solely for use on operating systems distributed under the
    terms of an OSI-approved open source license", unmodified, with the licence included
    (`:43-48`).

  It forbids reverse engineering and translation (`:52-63`). This is a reading of the text, not
  legal advice. Whether the 620.85.02 package's licence says the same is not verified.

## 5. Fitting RenkuOS's contribution rules

- **Licence: the RM fits D3.** ogkm's files are MIT, except where noted, and dual MIT/GPLv2
  only "when linked together to form a Linux kernel module" (`COPYING:2-26`). D3 accepts MIT
  (R4 §10). Files under another licence within ogkm have not been listed (§7).
- **Size: the RM doesn't fit RenkuOS/Source's pull request rules.**
  - About 1.6 million lines of RM and 0.5 million of shared code (§1.1).
  - RenkuOS/Source calls about 400 changed lines routine, and wants a splitting plan or
    approval at 1,000 (R4 §10).
  - Ways to deliver it are for R7. One is the RM as an unchanged vendor import with a small
    RenkuOS layer for review. Another is a separate package built from NVIDIA's release, as
    FreeBSD ships NVIDIA's driver as a port (§1.3).
  - **Direction (2026-12-04):** the separate package is preferred, so only users with an
    NVIDIA card install it. Size alone is not a blocker: RenkuOS/Source can approve an
    oversized pull request where one is needed. The design is still decided at R7.
  - Not checked: whether RenkuOSPorts packages kernel add-ons today. A search of its recipes
    was stopped, because the clone is blobless and fetched each file one at a time.
- **Following NVIDIA releases:**
  - Each new RM release needs its own two firmware files (§4), and a client that passes the
    version check (§3.1).
  - The OS layer is written against `os-interface.h` and `nv.h`. How much those change
    between releases has not been measured (§7).

## 6. The other routes, for comparison

- **A GSP client of our own (K3), from NVIDIA's headers:**
  - **What it would use:** the RM's GSP headers in ogkm, such as
    `src/nvidia/inc/kernel/gpu/gsp/` (`gsp_init_args.h`, `gsp_static_config.h`,
    `message_queue.h`), and the booter firmware embedded in the RM source, such as
    `src/nvidia/generated/g_bindata_kgspGetBinArchiveBooterLoadUcode_AD102.c`.
  - **What it would need:** our own memory manager, channel set-up and client interface.
  - **What it would still depend on:** NVIDIA's GSP firmware, which runs the GPU's management
    for the client.
- **Nova** (`linux-7.3/drivers/gpu/nova-core`, `drivers/gpu/drm/nova`):
  - **Its aim:** "intends to supersede the nouveau driver for NVIDIA GPUs based on the GPU
    System Processor (GSP)" (`Documentation/gpu/nova/index.rst:7-9`). nova-core is the base
    layer for nova-drm and a vGPU manager (`:21-24`).
  - **Today:**
    - nova-core boots the GSP (`gsp/boot.rs:34`) and reads its static information
      (`gpu.rs:391`). Its firmware interface is generated from the r570.144 headers
      (`gsp/fw.rs:5-8`). It knows Ada and AD107 (`gpu.rs:101-106`, `:128-129`).
    - nova-drm has three ioctls: get-param, GEM create and GEM info (`drm/nova/driver.rs:83-86`).
      It is "work in progress and may not be functional" (`drm/nova/Kconfig:15`).
  - **Size and licence:** nova-core is 13,354 lines of Rust; nova-drm 233. It is GPL-2.0
    (`gsp/fw/r570_144.rs:1`), so it is useful as a reading of how to boot the GSP, not as
    code.
- **nouveau, size only:**
  - all of `drivers/gpu/drm/nouveau` is 226,458 lines;
  - its GSP code is 16,690 (`nvkm/subdev/gsp`), with RM interfaces for r535 and r570
    (`nvkm/subdev/gsp/rm/`).

  Not used, by the user's direction.
- **FreeBSD:** NVIDIA's closed FreeBSD driver, 620.85.02 (§1.3). drm-kmod builds no nouveau
  (research plan §4, R0).
- **OpenBSD:** no NVIDIA driver. Its DRM port has `inteldrm`, `radeondrm`, `amdgpu` and Apple's
  `apldrm` (`openbsd-src/sys/dev/pci/drm/files.drm:129-130`, `:447-448`, `:598-599`,
  `:1485-1486`). There is no `nouveau` directory in `sys/dev/pci/drm`.

## 7. Not verified

- **Building with RenkuOS's cross compiler,** and linking `nv-kernel.o`, which has 14 MB of
  text, into a RenkuOS kernel add-on. Whether the add-on loader takes an object that size.
- **Which of the 437 symbols an RTX 4060 actually reaches,** and so which can be stubs. This
  covers the `libspdm_*` crypto, which is expected to serve confidential computing only. That
  expectation is unverified.
- **Which `kernel-open/nvidia` files a port needs.** §1.1's list of other-hardware files is by
  file name.
- **How much `os-interface.h`, `nv.h` and the client interface change between RM releases**
  (e.g. 570 to 620). ogkm 570.144 is cloned for this since 2026-12-04, but not compared yet.
- **The 620.85.02 firmware files:** their size, their licence, and whether the `.run` package
  can be unpacked without running it.
- **That the client sequences in §3.2 work from user space** for the 3D class: semaphore
  surfaces as Vulkan timelines, and sparse binding through `MAP_MEMORY_DMA` in queue order. No
  open user-space client was found to read.
- **Whether NVK needs changes outside `nvkmd`** beyond enumeration and sync types, for example
  where it reads nouveau-specific device information.
- **Whether the RM needs resizable BAR** on this card, and how it uses ACPI on a desktop.
- **Files in ogkm under licences other than MIT** ("except where noted", `COPYING:2`).
- **Whether RenkuOSPorts packages kernel add-ons** (§5).

## Licences of the sources drawn on

- **ogkm:** MIT, except where noted; dual MIT/GPLv2 only when linked into a Linux kernel
  module (`COPYING:2-26`).
- **GSP firmware in linux-firmware:** LICENCE.nvidia, redistributable for open-source
  operating systems, unmodified (§4).
- **Mesa `src/vulkan/runtime`:** MIT.
- **Linux Nova and nouveau:** GPL-2.0, read for comparison only.
- **OpenBSD `files.drm`, FreeBSD ports:** read for facts only.
- **RenkuOS/Source build rules:** MIT, read for facts only.
