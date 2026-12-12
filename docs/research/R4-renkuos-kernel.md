# R4. What RenkuOS's kernel offers a GPU driver

**Question** (research plan §4, R4): for each thing a GPU driver needs from the
kernel, what RenkuOS/Source provides, cited.

**Answer, in short.**

- **The building blocks are there:**
  - PCI with MSI and MSI-X, and 64-bit BARs;
  - physically contiguous and address-restricted allocation, write-combined mappings;
  - mapping physical memory or a kernel area straight into a chosen team;
  - condition variables, timers, interrupt handlers and DPC queues;
  - device publishing under `/dev`;
  - `close` and `free` hooks that also run when a team dies.
- **idumych's radeon_hd render node, now merged into `main`, uses all of them**
  (`/dev/gpu/radeon_hd/<n>`), and is a working example.
- **What isn't there:**
  - an IOMMU driver;
  - resizing a BAR;
  - a shared firmware loader (each driver reads its files itself);
  - an `mmap` hook for devices: `mmap()` works only on files backed by the file cache;
  - Linux-style device numbers: on devfs `st_rdev` is the vnode id.
- **Two conventions differ from Linux,** and matter to any Linux-shaped interface (R1):
  `errno` values are negative, and `ioctl()` takes a length argument.
- **The licence rule is decided** (RenkuOS/PlanAndGovernance D3):
  - new code is MIT, or BSD/ISC;
  - other licences need a per-case council decision;
  - copyleft granted an exception lands only as a loadable add-on in its own package.

Sources:

- renkuos-source at `c661e7e8` (hrev60072+2416; moved from `ba6f37a4` on 2026-12-12,
  M0 §11), with the history since `hrev60072` fetched for §11;
- renkuos-planandgovernance at `9ed3893a`;
- idumych-radeon-gfx8 at `f19d32da`.

All were read from source except §0, which was seen on hardware.

## 0. Seen on hardware

RenkuOS hrev60072+1680, an RX 9060 XT (1002:7590, revision c0). This is the boot log in
`/boot/system/var/log/syslog`, read over ssh on 2026-12-04; one boot.

- **BAR0:** 16 GiB at 0x7800000000, prefetchable 64-bit (flags 0c). That is the whole VRAM,
  so the firmware has already resized it.
- **BAR2:** 256 MiB, 64-bit.
- **BAR4:** 256 bytes of I/O.
- **BAR5:** 512 KiB of 32-bit memory.
- **Capabilities:** "vendspec, PM, PCIe, MSI". There is no MSI-X capability in the list.
- **Extended capabilities** include "Resizable Bar", "Process Address Space Id", "Access
  Control Services" and "Advanced Error Reporting".
- **The PCI bus manager mapped and printed 64-bit BARs** above 4 GiB without trouble.

## 1. PCI, MSI, MSI-X and large BARs

- **The PCI module** (`renkuos-source/headers/os/drivers/PCI.h:129-228`) offers:
  - config-space access;
  - capability and extended-capability lookup (`:151`, `:178`);
  - `reserve_device` (`:159`);
  - power states (`:186-187`);
  - MSI (`get_msi_count`, `configure_msi`, `unconfigure_msi`, `enable_msi`,
    `disable_msi`, `:189-212`);
  - MSI-X (`get_msix_count`, `configure_msix`, `enable_msix`, `:214-228`).
- **MSI-X is implemented:** `PCI::GetMSIXCount`, `ConfigureMSIX` and `EnableMSIX` are at
  `src/add-ons/kernel/bus_managers/pci/pci.cpp:2350`, `:2364` and `:2455`. It is torn down
  through `unconfigure_msi`, which calls `_UnconfigureMSIX` (`:2254-2260`).
- **64-bit BARs:**
  - `pci_info` stores each BAR as 32-bit words (`PCI.h:53-55`);
  - the bus manager sizes a 64-bit BAR from both registers (`pci.cpp:1490-1515`);
  - a driver reads the upper half from the next BAR slot or from config space.
- **Resizable BAR:** only named, `PCI_extcap_id_resizable_bar` (`PCI.h:855`), and printed
  as "Resizable Bar" (`pci_info.cpp:396-397`). Nothing resizes a BAR. Linux's amdgpu does
  (`linux-7.3/drivers/gpu/drm/amd/amdgpu/amdgpu_device.c:1091-1157`,
  `amdgpu_device_resize_fb_bar`). On the card above the firmware has done it (§0).
  Whether every firmware does is unknown.

## 2. Physical memory, contiguous allocation, IOMMU

- **Allocation and its restrictions:**
  - `create_area` locking modes: `B_FULL_LOCK`, `B_CONTIGUOUS` and their `B_32_BIT_` forms
    (`headers/os/kernel/OS.h:73-77`);
  - the kernel-private `create_area_etc` takes a team, and both virtual and physical address
    restrictions (`headers/private/kernel/vm/vm.h:75-79`; the restriction structures are at
    `vm/vm_types.h:41-62`). That covers "below 4 GiB", alignment and contiguity.
- **Physical addresses of memory:** `get_memory_map_etc` and `lock_memory_etc` work for any
  team (`headers/os/drivers/KernelExport.h:187-196`).
- **Mapping device memory:**
  - `map_physical_memory` (`KernelExport.h:198-200`);
  - memory types `B_UNCACHED_MEMORY` and `B_WRITE_COMBINING_MEMORY` (`KernelExport.h:118-119`);
  - `vm_set_area_memory_type` (`vm.h:118`).
- **IOMMU: none.** A case-sensitive search for `IOMMU`, `DMAR`, `VT-d` and `AMD-Vi` in
  `src/system`, `headers` and the bus managers finds only:
  - ACPICA table definitions;
  - a PCI class constant (`PCI.h:545`);
  - an AtomBIOS flag.

  So devices see physical addresses. GPU page tables point at physical pages directly.

## 3. Mapping buffers into a team, and sharing them

- **Into any team, from the kernel** (`vm.h`):
  - `vm_map_physical_memory(team, …)`: physical memory such as a VRAM BAR range (`:96-98`);
  - `vm_clone_area(team, …, kernel)`: a clone of a kernel area such as a GTT buffer
    (`:111-113`);
  - `transfer_area`: hand an area to another team (`:80-81`);
  - `create_area_etc(team, …)` (`:75`).
- **Between teams, from userspace:** `clone_area` (`OS.h:102`), if the area is
  `B_CLONEABLE_AREA` (`OS.h:97`).
- **`mmap()` of a device does not work.**
  - Devices are reached through `device_hooks`: open, close, free, control, read, write,
    select, deselect, readv and writev. There is no mmap hook (`headers/os/drivers/Drivers.h:45-57`).
  - `mmap()` of a file descriptor ends in `_vm_map_file`
    (`src/system/kernel/vm/vm.cpp:2283-2287`). That takes the vnode's file cache
    (`:2401`), with the comment "this only works for file systems that use the file cache"
    (`:2399`).
  - So the Linux pattern NVK and RADV use, `mmap(drm_fd, buffer_offset)`
    ([R1](R1-nvk-radv-kernel-interface.md) §2.3, §3.2), has no counterpart.
- **radeon_hd's way:** an ioctl maps the buffer into the calling team and returns the
  address (`src/add-ons/kernel/drivers/graphics/radeon_hd/render_node.cpp:1535-1565`):
  - VRAM with `vm_map_physical_memory`, write-combined;
  - GTT with `vm_clone_area` of the kernel's area;
  - both as `B_KERNEL_AREA`, so the team cannot delete or reprotect them.
  - Since `dd4c1fd9` (in this pin) the physical address comes from the driver's own copy
    (`radeon_hd_private.h:47-52`), not from the shared-info area a program can write
    (R9 §5.1).
- **Passing descriptors between teams** (for dma-buf-like sharing): Unix sockets carry
  `SCM_RIGHTS` (`src/add-ons/kernel/network/protocols/unix/unix.cpp:315-316`, `:345`).

## 4. Cleanup when a team dies

- **A dying team's descriptors are closed** (`free_io_context`,
  `src/system/kernel/fs/vfs.cpp:3677-3692`), so a device's `close` and then `free` hooks run.
- **radeon_hd frees everything a client allocated in its free hook,** "which Haiku also runs
  when the owning team dies" (`render_node.cpp:9-10`).
- **Watching a team directly:** `start_watching_team` (`headers/private/kernel/team.h:56`),
  with `TEAM_REMOVED` (`:15`).

## 5. Waits, timers, interrupts, deferred work

- **Condition variables** (`headers/private/kernel/condition_variable.h`):
  - `Wait` with flags and a timeout (`:32-33`);
  - `NotifyOne` and `NotifyAll`, also on an arbitrary object (`:61-65`);
  - a waiter that waits under a mutex (`:71-72`).
- **Interrupts:** `install_io_interrupt_handler` and `remove_io_interrupt_handler`
  (`KernelExport.h:170-173`). A handler returns `B_HANDLED_INTERRUPT` or
  `B_INVOKE_SCHEDULER` (`:77-78`). MSI and MSI-X vectors from §1 are installed the same way.
- **Timers:** `add_timer` and `cancel_timer` (`KernelExport.h:175-177`).
- **Deferred work:**
  - DPC queues, from the `dpc` module (`new_dpc_queue`, `queue_dpc`,
    `headers/os/drivers/dpc.h:18-25`);
  - kernel threads, `spawn_kernel_thread` (`KernelExport.h:180`).

radeon_hd's fences are signalled from its interrupt handler. That design is in the merged
`gfx8/Fence.cpp` and `gfx8/IhRing.cpp`; the code was not traced for this note.

## 6. Loading firmware

- **There is no kernel firmware API.** No `request_firmware`, `firmware_get` or
  `load_firmware` exists in `headers/`.
- **Each driver opens and reads its files** from the data directories:
  - radeon_hd: `Gpu::LoadFirmware`, `src/add-ons/kernel/drivers/graphics/radeon_hd/gfx8/Gpu.cpp:205-234`.
    It searches the non-packaged system and user data directories, then
    `/boot/system/data/firmware/amdgpu`. Its comment says the kernel's `open()` and `read()`
    work from any thread.
  - Others: `B_SYSTEM_DATA_DIRECTORY` with `find_directory` in
    `src/add-ons/kernel/drivers/audio/intel_lpe/intel_lpe.cpp:370-378` and
    `network/wlan/broadcom43xxn/brcms/glue_attach.c:58-60`, `:111-114`.
- **The paths match Linux's layout:** linux-firmware's `amdgpu/` and `nvidia/` directories
  go under `data/firmware/` as they are.

## 7. Publishing devices

- **A legacy driver** exports `init_hardware`, `publish_devices`, `find_device`,
  `init_driver` and `uninit_driver` (`Drivers.h:60-66`).
- **Inside the kernel,** `devfs_publish_device` and `devfs_unpublish_device` add nodes at
  run time (`headers/private/kernel/fs/devfs.h:27-30`).
- **radeon_hd** publishes its render nodes as `gpu/radeon_hd/<n>`
  (`radeon_hd/driver.cpp:913`), apart from its display node under `graphics/`.
- **Device numbers:** devfs sets `st_rdev` to the vnode id
  (`src/system/kernel/device_manager/devfs.cpp:1888-1889`). There is no major/minor split.
  libdrm classifies DRM nodes by major and minor number
  ([R1](R1-nvk-radv-kernel-interface.md) §4.2).

## 8. The graphics driver and accelerant interfaces, and app_server

- **The accelerant** is an add-on with one entry point, `get_accelerant_hook`
  (`headers/os/add-ons/graphics/Accelerant.h:18-24`). It hands out hooks by feature:
  - required: `B_INIT_ACCELERANT`, `B_CLONE_ACCELERANT`, `B_SET_DISPLAY_MODE`,
    `B_GET_FRAME_BUFFER_CONFIG`, `B_ACQUIRE_ENGINE` (`:29-66`);
  - the frame buffer described by `frame_buffer_config` (`:134`).
- **app_server** scans `/dev/graphics/` for devices
  (`src/servers/app/drawing/interface/local/AccelerantHWInterface.cpp:275-284`), falling
  back to `vesa` and `framebuffer` (`:240-241`, `:290-295`). It then asks each device for
  `B_GET_ACCELERANT_SIGNATURE` (`:310`) and loads that accelerant (`:333-338`).
- **So a render node must not be published under `/dev/graphics/`,** or app_server tries it
  as a display. radeon_hd keeps its render nodes in `/dev/gpu/` for this reason.
  The research plan's §1 keeps the display on the existing driver at first, which this
  allows.

## 9. Conventions that differ from Linux

- **`errno` values are negative.**
  - `B_TO_POSIX_ERROR` keeps the negative error codes unless a program defines
    `B_USE_POSITIVE_POSIX_ERRORS` (`headers/os/support/Errors.h:120-127`);
  - the error bases start at `INT_MIN` (`:13`, `:23`).

  Mesa's and libdrm's "return `-errno`" convention flips sign
  ([R1](R1-nvk-radv-kernel-interface.md) §4.3).
- **`ioctl()` passes a length:** `ioctl(fd, op, argument, size)`, through `__ioctl`
  (`headers/posix/unistd.h:380-393`). Linux encodes the size in the request number. A driver
  copies user buffers with `user_memcpy` (`KernelExport.h:237`), and checks them with
  `IS_USER_ADDRESS` (`headers/private/kernel/kernel.h:37-41`).

## 10. Contribution rules that shape the work

From RenkuOS/Source `AGENTS.md`:

- **Size:** "~400 changed lines is routine"; 1,000 needs "an explicit splitting plan or the
  appropriate approval" (`:56-57`). One logical change per pull request (`:50`).
- **Testing:** drivers are tested on hardware, with the model and PCI ID recorded (`:71`).
  Kernel and VM code needs "substantially stronger testing" (`:72`). Each PR has a "How this
  was tested" section (`:75`).
- **Provenance:**
  - new files carry an SPDX identifier (`:92`);
  - imported code carries `Ported-from:` and `Ported-from-license:` trailers (`:94-99`);
  - every commit has `Signed-off-by:` (`:107`); `Assisted-by:` is the format for tools
    (`:131`);
  - machine-assisted work is allowed, and reviewed like any other (`:33`, `:176`).
- **Licences:** decided by the project's governance repository, which `AGENTS.md:14-18`
  defers to. Decision D3, "MIT only, unless already used" (*decided*,
  `renkuos-planandgovernance/DECISIONS.md:55-73`):
  - new code is MIT, and MIT-compatible permissive licences (BSD, ISC) are accepted;
  - non-MIT licences already in the inherited Haiku code stay as they are;
  - anything else needs a stated reason and a per-case council decision;
  - if a copyleft exception is granted, the code lands as a loadable kernel add-on in its
    own package, never statically linked into the kernel.

  Recorded as §3 of the research plan asks: this shapes how pull requests are made. Code taken from
  GPL-only Linux files would need that council decision.

## 11. The existing GPU work, as of this pin

- **idumych's radeon_hd series is merged.** RenkuOS/Source #739 to #749 were merged into
  `main` between 2026-12-01 and 2026-12-03 (`git log` on the renkuos clone, e.g.
  `08868b19` for #739, `9bb99527` for #749). At `ba6f37a4` (hrev60072+1826, this note's
  first pin) `main`'s radeon_hd driver and `headers/private/graphics/radeon_hd/` were
  identical to idumych-radeon-gfx8 at `f19d32da` (`diff -rq`, no differences).
- **One change since, a security fix:** `dd4c1fd9` (2026-12-07, GHSA-6x3v-ccg6-mwff) keeps
  the driver's own copies of the framebuffer's address and sizes, which the render node
  used to read from the client-writable shared-info area (R9 §5.1). It is the only commit
  between `ba6f37a4` and this pin that touches radeon_hd's kernel driver (`git log
  --no-merges -- src/add-ons/kernel/drivers/graphics/radeon_hd`); `diff -rq` against
  idumych-radeon-gfx8 shows `radeon_hd.cpp`, `radeon_hd_private.h` and `render_node.cpp`.
- **atomozero's PowerVR driver is merged:** #712 as `2432adf8` and #719 as `cd67ef05`
  (2026-12-04), so `src/add-ons/kernel/drivers/gpu/powervr_jh7110/` is in this pin. It was
  not in `ba6f37a4`.

## 12. Not verified

- Whether a GPU's MSI or MSI-X interrupts work through this PCI code. The RX 9060 XT lists
  no MSI-X capability (§0). Which one amdgpu uses on it is for R3.
- How fast `vm_map_physical_memory` is with many buffers, and how many areas a team may
  have. The Vulkan drivers can create thousands of buffers. radeon_hd's "mapping limit"
  (commit `28d46cc0`) suggests a limit exists; not read.
- Whether app_server and the VESA or framebuffer driver keep working while another driver
  owns the GPU's BARs and interrupts. Not tested.
- Large-page or huge-page mappings for VRAM. Not looked for.

## Licences of the sources drawn on

- **RenkuOS/Source:** MIT for the Haiku-derived code read here (`vm.cpp` header;
  `License.md`). Some files carry other licences (`License.md:1-5`).
- **radeon_hd's render node:** MIT (`radeon_gpu.h` SPDX header).
- **RenkuOS/PlanAndGovernance:** documents, not code; no licence file was checked.
