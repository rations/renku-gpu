# R9. The security model for GPU drivers on RenkuOS

**Question** (research plan §4, R9; AGENTS.md §9): what Linux's DRM, the BSDs, NVIDIA's open
kernel modules and RenkuOS each do to keep a GPU driver safe, and what that gives this project
as a threat model and as a checklist for every milestone and pull request.

**Answer, in short.**

- **Linux keeps GPU access safe through six things:**
  - file permissions on two kinds of device node, a render node for any program and a
    primary node for the display server;
  - a permission flag on every ioctl;
  - handles that belong to one open file;
  - a GPU address space per open file;
  - buffers cleared before they are handed out;
  - firmware that the GPU itself checks for a valid signature.

  The kernel does not read command buffers on current AMD GPUs. The GPU's own page tables and
  its privileged-register checks keep a program inside its own memory. (§1)
- **NVIDIA's open modules have their own model:**
  - Client handles are tied to the open file.
  - Most control calls are open to everyone, but 265 need "administrator", and 114 are for the
    kernel only.
  - An administrator may map all of the GPU's register space (BAR0) into its own address
    space. (§2)
- **The BSDs keep Linux's model.** Each maps `capable()` to its own notion of "superuser".
  OpenBSD adds `pledge("drm")`, which allows only render-node ioctls and three others. (§3)
- **RenkuOS today has no boundary between programs.**
  - Every program runs as uid 0 (seen on the AMD machine: 28 of 28 teams).
  - devfs checks no permissions on open.
  - Any program can install a kernel add-on.

  What does hold:
  - each team's memory is its own;
  - kernel areas can't be cloned from userland;
  - `user_memcpy` refuses ranges that cross into the kernel;
  - SMEP and SMAP are on.

  There is no IOMMU, so a GPU that is told a wrong address reaches all of memory. Multi-user
  is deferred by governance. (§4)
- **So the threat model is about bugs and untrusted content,** not about one user against
  another, for now:
  - a program, or content it processes (a web page's WebGL or WebGPU, a game, a shader), must
    not be able to crash the kernel, reach memory that isn't its own, or read another
    program's pixels;
  - the design must already be right for the day RenkuOS has several users. (§6)
- **The central decision: what "privileged" means.**
  - The imported code asks `capable(CAP_SYS_ADMIN)`, `capable(CAP_SYS_NICE)` and NVIDIA's
    `os_is_administrator()`.
  - Answered as "uid 0", every program would be privileged. Any program could then take the
    display and map all of an NVIDIA card's registers, and so all of memory.
  - Recommended: these answer **no** for every program. Display control goes to the first
    opener of the display node, which app_server is, as in Linux.
  - The person chose this, and S2–S5 as recommended, on 2026-12-04. (§7, S1–S5)
- **idumych's radeon_hd render node is careful.** It:
  - checks sizes exactly;
  - binds each descriptor to the team that opened it;
  - clears memory before handing it out;
  - checks every submitted command buffer against the client's own mappings.

  The existing **display** driver is the exception: it hands app_server a read-write clone of
  the card's register BAR, as a cloneable area that any team can find by name. (§5)
- **The checklist is §8.** Every milestone and pull request is checked against it.

Sources:

- linux-7.3 (`v7.3`), with `Documentation/gpu`, `Documentation/driver-api`,
  `Documentation/arch/x86` and `drivers/iommu` added to the sparse checkout for this note;
- open-gpu-kernel-modules-620.85.02;
- openbsd-src at `23070707` (`sys/kern` and `sys/sys` added for `pledge`);
- freebsd-src-15.1.0 and drm-kmod-6.14;
- renkuos-source at `c661e7e8` (hrev60072+2416; moved from `ba6f37a4` on 2026-12-12, M0 §11);
- renkuos-planandgovernance at `9ed3893a`;
- idumych-radeon-gfx8 at `f19d32da` (identical to the series as merged, R4 §11; renkuos-source
  has the fix in §5.1 since);
- atomozero-powervr at `1d19807f`.

All were read from source, except where §4 says "seen", which was read on the AMD machine
over ssh on 2026-12-04 (RenkuOS hrev60072+1680), read-only.

## 1. Linux's DRM model

### 1.1 Two device nodes

- **The primary node** (`card<n>`) carries display control and the old interfaces. **The
  render node** (`renderD<n>`) carries only "non-global rendering commands": no mode setting,
  no privileged ioctls (`linux-7.3/Documentation/gpu/drm-uapi.rst:129-151`).
- **Render nodes exist to stop leaks between programs.** They "are designed to avoid the
  buffer-leaks, which occur if clients guess the flink names or mmap offsets on the legacy
  interface" (`drm-uapi.rst:159-161`).
- **Access to each node is decided by file permissions** (`drm-uapi.rst:166-168`). Sharing
  between programs goes through PRIME, that is dma-buf file descriptors. "New clients must not
  use the insecure FLINK interface" (`drm-uapi.rst:169-173`).

### 1.2 The permission flag on every ioctl

- **Four flags** (`linux-7.3/include/drm/drm_ioctl.h:80-122`):
  - `DRM_AUTH`: a render node, or an authenticated primary-node client;
  - `DRM_MASTER`: the current display master only, for "any ioctl which can change the modeset
    or display state";
  - `DRM_ROOT_ONLY`: `CAP_SYS_ADMIN`;
  - `DRM_RENDER_ALLOW`: allowed on the render node. Anything without it is refused there.
- **One function checks them all** before the handler runs
  (`linux-7.3/drivers/gpu/drm/drm_ioctl.c:611-633`, called at `:813`).
- **Examples:**
  - `GEM_FLINK` and `GEM_OPEN` are `DRM_AUTH` only, so never on a render node (`:673-674`);
  - PRIME export and import are `DRM_RENDER_ALLOW` (`:680-681`);
  - `MODE_SETCRTC`, `MODE_ATOMIC` and `MODE_CREATE_LEASE` are `DRM_MASTER` (`:687`, `:714`,
    `:744`).
- **Every amdgpu ioctl is `DRM_AUTH|DRM_RENDER_ALLOW`,** except `AMDGPU_SCHED`, which is
  `DRM_MASTER` (`linux-7.3/drivers/gpu/drm/amd/amdgpu/amdgpu_drv.c:3094-3115`). It overrides
  the priority of another open file, or of one of its contexts, named by a file descriptor
  (`amdgpu_sched.c:34-48`, `:61-74`).

### 1.3 How an ioctl's argument is copied

`drm_ioctl` (`drm_ioctl.c:833-932`):

- **The table index is clamped against speculation** with `array_index_nospec` (`:864`,
  `:870`).
- **The kernel's own size wins:** it takes the handler and the structure size from its own
  table, "Do not trust userspace, use our own definition" (`:874`, `:887`).
- **Only what the caller declared is copied in,** and the rest of the kernel buffer is zeroed
  (`:906-912`). So an older program with a shorter structure gets zeros, never stale kernel
  data.

`copy_from_user` itself does the following (`linux-7.3/include/linux/uaccess.h:166-191`,
`:218-223`):

- it checks the range with `access_ok`;
- it stops speculation past that check;
- on a fault, it zeroes what it did not copy.

`kmalloc_array` returns `NULL` when the count times the size overflows
(`linux-7.3/include/linux/slab.h:1205-1212`). DRM's syncobj code relies on it for counts
taken from programs (`linux-7.3/drivers/gpu/drm/drm_syncobj.c:1054`, `:1274`, `:1608`).

### 1.4 DRM master and authentication

- **There is one current master per device.** It is the first opener of the primary node, or
  the holder of `SET_MASTER` (`linux-7.3/drivers/gpu/drm/drm_auth.c:43-62`).
- **`SET_MASTER` and `DROP_MASTER` are allowed to the process that was master before, or to
  `CAP_SYS_ADMIN`** (`drm_auth.c:233-243`).
- **Root is always authenticated** on the primary node: `file->authenticated =
  capable(CAP_SYS_ADMIN)` (`linux-7.3/drivers/gpu/drm/drm_file.c:148-149`).
- **`GETFB` and `GETFB2` return a handle to the screen's buffer only to the master or to
  `CAP_SYS_ADMIN`.** Everyone else gets handle 0, so a program can't read another program's
  screen (`linux-7.3/drivers/gpu/drm/drm_framebuffer.c:551-560`).
- **Leases** let the master give part of the display (an output, a plane) to another
  program, until it revokes them (`linux-7.3/drivers/gpu/drm/drm_lease.c:19-43`). This is the
  mechanism for `BWindowScreen`-like full-screen programs (R8 §2.4).

### 1.5 Handles, names and mappings belong to one open file

- **GEM handles live in a table of the open file** (`linux-7.3/drivers/gpu/drm/drm_gem.c:1104-1107`).
  They are released when it closes (`:1120-1125`).
- **flink names are global to the device** (`dev->object_name_idr`, `drm_gem.c:158`, `:967`).
  Any authenticated client can open any name by number. That is why they are insecure
  (§1.1).
- **mmap offsets are global, but each object records which open files may map it**
  (`drm_gem.c:509`). A program that guesses another's offset gets `-EACCES`
  (`linux-7.3/drivers/gpu/drm/drm_vma_manager.c:63-68`, checked at `drm_gem.c:1307`).
- **A CPU mapping holds a reference on the buffer,** taken again when a mapping is copied on
  `fork()` (`drm_gem_vm_open`, `drm_gem.c:1175-1180`, `:1237`). The memory is not freed while
  any mapping of it exists.

### 1.6 One GPU address space per open file

- **amdgpu gives each open file its own GPU virtual memory** (`amdgpu_vm_init`). It also gives
  it a PASID, the tag that GPU page faults carry
  (`linux-7.3/drivers/gpu/drm/amd/amdgpu/amdgpu_kms.c:1486-1507`).
- **On close it tears down the contexts, the address space and the buffer lists**
  (`amdgpu_kms.c:1607-1624`).

### 1.7 Command buffers

- **On current AMD GPUs, the kernel does not read command buffers.** Only rings with a
  `parse_cs` or `patch_cs_in_place` hook are read (`amdgpu_cs.c:1040-1084`). Those are the old
  UVD and VCE video blocks, VCN 1.0, 3.0 and 4.0, and JPEG. GFX, SDMA and VCN 5 have none
  (by `grep`: `.parse_cs` and `.patch_cs_in_place` are set only in `uvd_*`, `vce_*`,
  `vcn_v1_0.c`, `vcn_v3_0.c`, `vcn_v4_0.c` and `jpeg_*` files).
- **The hardware enforces the limits instead:**
  - the commands run in the submitting file's GPU address space (§1.6);
  - the GFX12 command processor raises an interrupt for an "Illegal register access",
    "Illegal opcode" or "Illegal instruction" in a command stream. The driver then handles
    the fault (`linux-7.3/drivers/gpu/drm/amd/amdgpu/gfx_v12_0.c:5103-5127`).
- **Higher-priority queues need `CAP_SYS_NICE` or the master.** This covers contexts
  (`amdgpu_ctx.c:100-114`) and user queues (`amdgpu_userq.c:629-642`).

### 1.8 Memory is cleared before reuse

- **amdgpu always asks for cleared VRAM** for a program's buffer: "always clear VRAM"
  (`amdgpu_gem.c:454-455`). It also wipes VRAM on release (`amdgpu_gem.c:180`).
- **TTM clears system pages:**
  - for device buffers, they are allocated zeroed (`linux-7.3/drivers/gpu/drm/ttm/ttm_tt.c:80-82`,
    `ttm_pool.c:799-800`);
  - pages given back to its pool are cleared (`ttm_pool.c:330-336`).
- **`userptr` buffers** (a program's own memory given to the GPU):
  - Address and size must be page-aligned, and unknown flags are refused (`amdgpu_gem.c:534-544`).
  - A buffer the GPU may write must be registered for change notification (`:546-549`).
  - It must also be writable by the program: the pages are faulted with write access
    (`amdgpu_hmm.c:187-188`).
  - The GPU page is marked writable only if the buffer isn't read-only
    (`amdgpu_ttm.c:1480-1481`).

### 1.9 IOMMU and firmware

- **With an IOMMU, a device reaches only memory mapped for it.** amdgpu asks whether the
  IOMMU translates or maps memory one to one (`amdgpu_device.c:3640-3670`). Linux can run
  without one.
- **AMD:**
  - "When a specific firmware is loaded into memory, the PSP takes steps to ensure it has a
    valid signature." The PSP also keeps loaded firmware in a Trusted Memory Area "so the OS or
    driver can't corrupt them at runtime" (`linux-7.3/Documentation/gpu/amdgpu/driver-core.rst:98-103`).
  - Current chips load through the PSP unless the `fw_load_type` parameter forces "direct"
    (0) or "RLC backdoor" (3) loading (`amdgpu_ucode.c:591-597`; `amdgpu_drv.c:385`).
- **NVIDIA** (Nova's documents, "current as of the Ampere GPU family",
  `linux-7.3/Documentation/gpu/nova/core/fwsec.rst:7-9`):
  - Heavy-secure ucode carries a signature that "is verified at boot … by the hardware
    itself" (`Documentation/gpu/nova/core/falcon.rst:30-38`).
  - Light-secure GSP-RM is authenticated by heavy-secure Booter: "Hardware (Boot ROM …) → HS
    ucode → LS/NS ucode" (`falcon.rst:41-49`, `:70-78`).
- **Not verified:**
  - that this holds unchanged for Ada (AD107);
  - whether either vendor's firmware refuses older, still-signed versions (anti-rollback).

### 1.10 Hangs, limits and debugging interfaces

- **A hung job is detected by a timeout and the GPU is reset.**
  - amdgpu's `lockup_timeout` defaults to 2000 ms (`amdgpu_drv.c:364-365`).
  - Fences carry the error, and the context that caused it is reported as guilty
    (`linux-7.3/Documentation/gpu/drm-uapi.rst:294-334`; `amdgpu_ctx.c:551-593`).
  - After a reset, "KMD should reject new command submissions for affected contexts"
    (`drm-uapi.rst:331-333`).
- **Memory limits:**
  - TTM has global page limits (`ttm_tt.c:52-59`);
  - the dmem cgroup can charge VRAM to a group (`ttm_resource.c:417`).

  Without them, one program can fill VRAM.
- **amdgpu's debugfs files read and write raw registers and GPU memory**
  (`amdgpu_debugfs.c:210-212`; `amdgpu_ttm.c:2924-2991`). They are for root on a debug
  filesystem.
- **Display input is untrusted too.** A monitor or cable supplies the EDID, and DRM checks
  each block's checksum before use (`drm_edid.c:1892-1914`).
- **The display code needs deep stacks.** DC's DML code is allowed stack frames up to 3 KiB
  (`linux-7.3/drivers/gpu/drm/amd/display/dc/dml2_0/Makefile:30-44`).

## 2. NVIDIA's open kernel modules (Decision 3, K2)

- **Privilege levels** (`open-gpu-kernel-modules-620.85.02/src/common/sdk/nvidia/inc/nvsecurityinfo.h:36-46`):
  - a call from a program is `USER`, or `USER_ROOT` if `osIsAdministrator()` is true
    (`src/nvidia/arch/nvalloc/unix/src/escape.c:385`;
    `src/nvidia/src/kernel/rmapi/entry_points.c:185`);
  - on Linux that is `capable(CAP_SYS_ADMIN)` (`kernel-open/nvidia/os-interface.c:474-476`;
    `kernel-open/common/inc/nv-linux.h:524`).
- **Each control call carries a flag** (`src/nvidia/inc/kernel/rmapi/control.h:170-236`):
  - `NON_PRIVILEGED`: anyone;
  - `PRIVILEGED`: `USER_ROOT` or the kernel;
  - no flag: the kernel only;
  - `INTERNAL`: RM itself.

  It is checked in `rmControlValidateClientPrivilegeAccess` (`src/nvidia/src/kernel/rmapi/control.c:676-715`).
- **Counting `/*flags=*/` in `src/nvidia/generated/*_nvoc.c`:** 1,412 exported methods, of
  which:
  - 778 are non-privileged;
  - 265 privileged;
  - 114 kernel-only;
  - 255 internal.

  This is a count of the generated tables, not a list.
- **An administrator may map all of BAR0, the register space:**
  - `NV01_MEMORY_LOCAL_PRIVILEGED` covers the whole BAR (`src/nvidia/src/kernel/mem_mgr/reg_mem.c:50-57`);
  - it may be allocated by anyone (`RS_FLAGS_ALLOC_NON_PRIVILEGED`,
    `src/nvidia/src/kernel/rmapi/resource_list.h:559-565`);
  - mapping it for the CPU needs `rmclientIsAdmin` (`src/nvidia/src/kernel/rmapi/mapping_cpu.c:626-635`;
    `client.c:430-440`).

  Register operations skip their allow-list for an administrator (`src/nvidia/src/kernel/gpu/gpu_access.c:1245-1255`).
- **Client handles are tied to the open file:**
  - in strict mode, a client may be used only through the file that created it
    (`src/nvidia/src/kernel/rmapi/client.c:796-805`; `escape.c:389-391`);
  - strict mode is the default (`src/nvidia/generated/g_system_nvoc.c:111-112`);
  - the non-strict check compares the user and the process (`client.c:529-555`).
- **mmap contexts are per open file** (`kernel-open/nvidia/nv-mmap.c:467-476`).
- **Device file permissions are set by a user-space helper, `nvidia-modprobe`,** from
  registry keys (`kernel-open/nvidia/nv-reg.h:89-161`, `:960-961`).
- **NVKMS modeset ownership:**
  - the first client to ask gets it;
  - a second is refused while it is held (`src/nvidia-modeset/src/nvkms.c:806-831`);
  - only the owner grants permissions to others (`nvkms.c:3304-3307`);
  - ownership is released on close (`src/nvidia-modeset/interface/nvkms-api.h:3446-3464`).

## 3. What the BSDs change

- **OpenBSD:**
  - `pledge("drm")` (`openbsd-src/sys/kern/kern_pledge.c:384`, `:1144-1151`) allows on a DRM
    device only ioctls marked `DRM_RENDER_ALLOW`, plus `GET_MAGIC`, `GEM_OPEN` and
    `GET_CLIENT` (`openbsd-src/sys/dev/pci/drm/drm_ioctl.c:760-796`). The first two are
    commented "dangerous, but we have to allow them until we have prime/dma-buf support".
  - `capable()` is "superuser" for `CAP_SYS_ADMIN` and `CAP_SYS_NICE`, and **panics on any
    other capability** rather than allowing it (`openbsd-src/sys/dev/pci/drm/include/linux/capability.h:14-24`).
  - `perfmon_capable()` is always false (`:26-30`).
  - The node type is taken from the minor number (`openbsd-src/sys/dev/pci/drm/drm_drv.c:1932-1937`).
- **FreeBSD:**
  - `capable()` goes through `priv_check`: `CAP_SYS_ADMIN` is `PRIV_DRIVER`, `CAP_SYS_NICE` is
    `PRIV_SCHED_SETPRIORITY` (`freebsd-src-15.1.0/sys/compat/linuxkpi/common/include/linux/capability.h:42-49`).
    So jails and MAC policies apply.
  - DRM nodes are created `0660`, owner root, group video (`drm-kmod-6.14/drivers/gpu/drm/drm_os_freebsd.h:15-17`;
    `drm_drv.c:1147`).

## 4. RenkuOS's model

### 4.1 Users and device permissions

- **The image has one user, uid 0:** `baron`, or the name set at build time, with group
  `root` (`renkuos-source/build/jam/images/definitions/common-tail:62-65`). **Seen** on the
  AMD machine:
  - `id` prints uid 0 and gid 0 (`root`);
  - all 28 running teams have uid 0.
- **devfs does not check permissions on open:**
  - device nodes are created `0644` (`renkuos-source/src/system/kernel/device_manager/devfs.cpp:832`);
    **seen:** `/dev/graphics/framebuffer` is `crw-r--r--`;
  - devfs has no `access` hook (`devfs.cpp:2038`), and `devfs_open` calls the driver's open
    without checking the mode (`devfs.cpp:1171-1213`);
  - the VFS's own `check_open_mode` checks only flag combinations (`renkuos-source/src/system/kernel/fs/vfs.cpp:5474-5502`).

  So even a team with another uid could open a device read-write. This was read from source,
  not tested, since the machine has no other user.
- **Any program can add kernel code:** the kernel loads drivers and modules from the user's
  non-packaged add-on folder (`renkuos-source/src/system/kernel/module.cpp:338-340`;
  `device_manager/legacy_drivers.cpp:260-262`). "Disable user add-ons" turns that off
  (`legacy_drivers.cpp:950`).
- **Governance defers multi-user:**
  - "Multi-user is deferred; encryption and a keystore are wanted sooner"
    (`renkuos-planandgovernance/engineering-charter.md:26`);
  - the scope is still open (`README.md:96-99`);
  - `SECURITY.md` is "needed before the first public ISO" (`README.md:75`);
  - anything handling a key needs two reviews (`REVIEW.md:316`).

### 4.2 Areas

- **A program cannot clone a `B_KERNEL_AREA`** (`renkuos-source/src/system/kernel/vm/vm.cpp:2517-2518`,
  `:2545-2546`).
- **Cloning another team's area needs `B_CLONEABLE_AREA`** (`vm.cpp:2552-2559`). The clone
  can't have more access than the source (`:2562-2573`).
- **`B_CLONEABLE_AREA` is a grant to every team:**
  - `find_area` looks up a name among all areas (`vm.cpp:5569-5572`), and programs can call it
    (`:5796-5805`);
  - the clone check does not look at the user;
  - a uid-0 team may list every team's areas, the kernel's included (`vm.cpp:5818-5825`,
    `:5850-5857`).
- **Areas created `B_FULL_LOCK` or `B_CONTIGUOUS` are cleared** unless the creator passes
  `CREATE_AREA_DONT_CLEAR` (`vm.cpp:1597-1598`, `:1843-1844`).
- **`fork()` copies every area of the team** (`renkuos-source/src/system/kernel/team.cpp:2277-2303`).
  - A `B_SHARED_AREA` is copied sharing its cache, which keeps a reference (`vm.cpp:3052`,
    `:3140-3144`).
  - Other writable areas are made copy-on-write (`:3146-3156`).
  - Nothing tells a driver that its mapping was copied. Linux, by contrast, takes a buffer
    reference for each copy (§1.5).

### 4.3 User memory

- **The rule** (`renkuos-source/docs/develop/kernel/system_calls.rst:160-170`):
  - never dereference a user pointer;
  - check it with `IS_USER_ADDRESS`;
  - copy with `user_memcpy`;
  - enforce maximum sizes;
  - fail with `B_BAD_ADDRESS`.
- **`IS_USER_ADDRESS` compares one address against the user range**
  (`renkuos-source/headers/private/kernel/kernel.h:36-44`; on x86_64 the user range is
  `0x100000` to just under `0x800000000000`, `headers/private/kernel/arch/x86/arch_kernel.h:50-53`).
- **`user_memcpy` refuses a range that wraps or crosses between user and kernel space**
  (`vm.cpp:4875-4888`, `:4895-4904`). It does not know which side should be the user's, so
  the caller's `IS_USER_ADDRESS` check is what stops a program passing a kernel address.
- **SMEP and SMAP are turned on when the CPU has them,** unless a safe-mode option disables
  them (`renkuos-source/src/system/kernel/arch/x86/arch_cpu.cpp:1644-1658`). A kernel access
  to user memory outside `user_memcpy` then panics (`arch_int.cpp:323-334`).
- **Address-space randomisation is on** unless `DISABLE_ASLR=1` is set (`team.cpp:1554-1555`).
- **No `array_index_nospec`:** no speculation-safe index helper was found in
  `headers/private/kernel` or the x86 kernel code (search for `array_index_nospec`,
  `speculation`, `lfence`; the only hit is an `lfence` in `arch/x86/64/atomic.h:12`).
  Linux's is in `linux-7.3/include/linux/nospec.h:55`, GPL-2.0 (`:1`).

### 4.4 Team death, stacks, IOMMU

- **Descriptors are closed when a team dies,** so a driver's `close` and `free` hooks run
  (R4 §4).
- **Kernel stacks are 16 KiB on x86_64,** with no guard page unless the kernel is built with
  `DEBUG_KERNEL_STACKS` (`kernel.h:69-80`). An overflow then overwrites the memory next to
  the stack.
- **There is no IOMMU driver** (R4 §2). Every DMA address a GPU is given is a physical address.

## 5. The existing RenkuOS GPU drivers

### 5.1 radeon_hd's render node (idumych)

What it checks (`idumych-radeon-gfx8/src/add-ons/kernel/drivers/graphics/radeon_hd/render_node.cpp`):

- **The length of each argument exactly,** both ends with `IS_USER_ADDRESS`, and wrap-around
  (`check_user_buffer`, `:501-511`).
- **The calling team:** the descriptor works only in the team that opened it, "not … one that
  inherited it across fork()" (`:2499-2503`; the team is recorded at open, `:2325`).
- **Every user-supplied structure is copied in before any lock is taken.** Counts and sizes
  are bounded: IB count, IB length, alignment, overflow, reserved fields zero (`:1747-1784`).
- **Every IB address must lie in the client's own executable mappings** (`:1812-1817`). The
  fence must be in a writable mapping of a buffer of its own (`:1819-1830`).
- **Freed memory the GPU may still reach is kept until the client's earlier work has
  finished.** No submission is made while such a range exists (`:21-29`, `:1793-1808`).
- **Memory is cleared before it is handed out:**
  - VRAM with `memset` (`:1344-1362`);
  - GTT as a fully locked area, which the VM clears (`:114-115`; §4.2).
- **CPU mappings are `B_KERNEL_AREA` in the client's team,** so the team can't delete,
  resize, clone or reprotect them. They are deleted before the memory is freed
  (`:1535-1563`, `:890-899`).

  VRAM mappings are `B_SHARED_AREA`. Per the comment, a `fork()`ed child then "has no PTEs and
  faults if touched" (`:1545-1549`). **Not verified here.**
- **Everything a client holds is released in its free hook.** If the GPU might still use
  something, it is leaked rather than freed (`:2383-2400`).
- **The debug ioctls are built only with `RADEON_GPU_DEBUG_IOCTLS`** (`:2538-2560`).

**Missed here first, and fixed in RenkuOS since (found 2026-12-12):** the render node took the
framebuffer's kernel address, physical address and sizes from the shared-info area, which any
team can clone and write (§5.2): `info.shared_info->graphics_memory_size` (`:318`),
`->frame_buffer` (`:550`, `:1173`, `:1361`) and `->frame_buffer_phys` (`:1553`). A program
that rewrote them could make the node clear memory at a kernel address of its choosing (the
`memset` at `:1361`), or map any physical memory into itself (`:1553`). RenkuOS fixed this in
`dd4c1fd9` (2026-12-07, public advisory GHSA-6x3v-ccg6-mwff, in hrev60072+2416): the driver
keeps its own copies (`renkuos-source/src/add-ons/kernel/drivers/graphics/radeon_hd/radeon_hd_private.h:47-52`),
and the node reads only those (`render_node.cpp:318`, `:1361`, `:1553` there). The same
commit moved intel_extreme's vblank semaphore out of its shared area. The lesson for this
design: a value the kernel reads back from memory a program can map is program input, under
§3's rules, however it got there. The register BAR is still cloneable at that pin (§5.2).

### 5.2 The existing display drivers' register sharing

- **radeon_hd's display driver maps the register BAR read-write, cloneable**
  (`renkuos-source/src/add-ons/kernel/drivers/graphics/radeon_hd/radeon_hd.cpp:756-759`). It
  does the same for its shared-info area (`:733-737`).
- **The accelerant clones both into app_server** (`renkuos-source/src/add-ons/accelerants/radeon_hd/accelerant.cpp:124-136`).
- **intel_extreme does the same** (`renkuos-source/src/add-ons/kernel/drivers/graphics/intel_extreme/intel_extreme.cpp:624`,
  `:664`).
- **Since a cloneable area is reachable by every team (§4.2),** any program can program the
  card's registers. With no IOMMU (§4.4), that reaches all of memory through the card's DMA.
  This is the accelerant design RenkuOS inherited from Haiku, not a fault of the render
  node.

### 5.3 atomozero's PowerVR driver

`atomozero-powervr/src/add-ons/kernel/drivers/gpu/powervr_jh7110/driver.cpp`:

- **Fixed-size arguments:** `copy_in` checks the exact length and `IS_USER_ADDRESS` of the
  start (`:1578-1582`); `user_memcpy` refuses ranges that cross into the kernel (§4.3).
- **Variable-length arguments are bounded:**
  - job count (`:1920-1930`);
  - stream size (`:1276-1286`).
- **Imported memory** (`import_area`, `:343-370`):
  - must be the caller's own area;
  - must be fully locked;
  - must be writable and not a kernel area. The comment cites the read-only commpage that
    "must not become writable through the GPU".
- **Command streams are checked in the kernel,** with Linux's pvr stream parser ported
  (`rogue/pvr_stream.cpp:722-729`, `GPL-2.0-only OR MIT`).
- **No check of the calling team was found in `powervr_control` (`:2316`).** `team` appears
  only where buffers are mapped (`:1022`, `:1071`, `:1136`). So a descriptor inherited or passed
  to another team works there. Whether that matters depends on S5 (§7).

## 6. Threat model

### 6.1 What is protected

- the kernel's memory and control flow;
- each program's memory, CPU and GPU;
- what is on the screen and in window buffers;
- the machine's availability;
- the integrity of firmware that runs on the GPU.

### 6.2 Who attacks, and from where

| | Attacker | Reaches the driver through |
|---|---|---|
| A1 | A program that calls the driver directly with hostile values | ioctl arguments, handles, sizes, sharing descriptors, `fork()` |
| A2 | Content that a trusted program passes to the GPU: a web page's WebGL or WebGPU, a game's shaders, a 3D model | command buffers and shaders, through Mesa |
| A3 | Another program that wants a program's pixels or memory | stale memory, guessed names or handles, the screen buffer |
| A4 | A display device | EDID, DisplayPort AUX and MST messages, hotplug storms |
| A5 | Firmware files on disk | replaced or older files in the firmware folder |
| A6 | (later) Another user, when RenkuOS has several | everything A1 has, but without uid 0 |

**Out of scope for now:**

- someone with physical access to the machine;
- a hostile PCIe device, since RenkuOS has no IOMMU (§4.4);
- a program that is already uid 0 and attacks the kernel by other means: it can install a
  kernel add-on (§4.1).

The last one does not make A1 and A2 moot: a driver bug lets ordinary programs and their
content do what only an add-on install could, at once and without a reboot.

### 6.3 Threats and how the design answers each

| # | Threat | Answer |
|---|---|---|
| T1 | A hostile ioctl argument corrupts kernel memory (A1) | Linux's argument handling kept as is: the kernel's own sizes, zero-fill, and `array_index_nospec` (§1.3). The shim's `copy_from_user` is `IS_USER_ADDRESS` plus `user_memcpy`, with the zero-fill on failure. `kmalloc_array` and friends keep their overflow checks. Fuzzing every ioctl (C11) |
| T2 | A command buffer or shader reaches memory outside its program (A2) | One GPU address space per open file (§1.6). The kernel alone writes GPU page tables. Page tables and kernel buffers never mapped into a program's GPU space. The hardware's privileged-register checks left on (§1.7) |
| T3 | The GPU is told a physical address it should not reach (bug, A1, A2) | Without an IOMMU this reaches all of memory (§4.4). So every DMA address comes from memory the driver itself allocated and pinned. All DMA mapping goes through one shim function, so an IOMMU can be added under it later (S4) |
| T4 | A program gets the card's registers (A1) | No register BAR, ROM or shared-state area is ever mapped into a program, cloneable or not (unlike §5.2). NVIDIA's BAR0 mapping and allow-list bypass stay administrator-only, and no program is an administrator (S1) |
| T5 | A program reads another's data from reused memory (A3) | Cleared on allocation, as amdgpu (§1.8) and radeon_hd (§5.1) do. The shim may not pass `CREATE_AREA_DONT_CLEAR` for a program's buffer |
| T6 | A program reaches another's buffer by guessing (A3) | No flink names, no global numbers. Sharing only by passing a descriptor (dma-buf, sync_file), as render nodes require (§1.1, §1.5). No `B_CLONEABLE_AREA` for buffers |
| T7 | A program uses memory after it is freed, through a leftover CPU mapping or `fork()` (A1) | Memory stays allocated while any CPU mapping of it exists, as Linux does (§1.5). RenkuOS gives no notice of copies on `fork()` (§4.2), so this needs a design and a test before M3 (C9) |
| T8 | A program takes the display, or reads the screen (A1, A3) | The master is the first opener of the display node, app_server, which opens it at start-up. `SET_MASTER` only for the team that was master. `GETFB` handles only for the master (§1.4). Full-screen programs get a lease (S2) |
| T9 | A program raises its GPU priority to starve others (A1) | High priority only for the master (S3) |
| T10 | A job hangs the GPU, or one program exhausts VRAM (A1, A2) | The timeout and reset of §1.10, with guilty contexts refused afterwards. A per-open-file VRAM and GTT limit (radeon_hd already has `RADEON_GPU_GTT_MAX_BYTES`, `render_node.cpp:1367`). CPU mappings of GPU memory are limited per team, over all its open files: 65,530 by default, as Linux's `vm.max_map_count` (§8, C10) |
| T11 | A team's death leaves GPU work or memory behind (A1) | The free hook waits for the client's work, then frees its address space and buffers. If it can't, it leaks rather than frees what the GPU may still use (as `render_node.cpp:2383-2400`) |
| T12 | A hostile EDID or DisplayPort message (A4) | DRM's checks kept, with nothing stubbed out. EDID and DP code fuzzed in user space, since it is plain parsing (C11) |
| T13 | Replaced or rolled-back firmware (A5) | Files only from the pinned linux-firmware or NVIDIA release, with checksums recorded (AGENTS.md §9). AMD's PSP and NVIDIA's boot ROM verify signatures (§1.9). `fw_load_type` fixed to PSP loading. Rollback: not verified (§1.9) |
| T14 | A shim turns a failing check into success (all) | The shim never returns success for something it does not do. Unhandled capabilities fail loudly, as OpenBSD's panic does (§3). Every stub is listed and reviewed (C3) |
| T15 | Deep display code overflows the 16 KiB kernel stack (A4, bugs) | Measure the deepest stack of the imported code (`-fstack-usage`) before M2, and run bring-up with `DEBUG_KERNEL_STACKS` guard pages (§4.4) |
| T16 | Debug interfaces left in (A1) | No raw register or memory access interface is built into release drivers (amdgpu's debugfs files, §1.10; radeon_hd's `RADEON_GPU_DEBUG_IOCTLS`, §5.1) |

## 7. Decisions for the person

These choose how imported checks are answered on RenkuOS. Each changes what a program can do,
so each needs the person's agreement (AGENTS.md §9).

**Decided 2026-12-04: all five as recommended below** (ARCHITECTURE.md §12).

- **S1. What "privileged" means.**
  - The question: Linux's `capable(CAP_SYS_ADMIN)` and NVIDIA's `os_is_administrator()`
    guard:
    - root authentication (§1.4);
    - stealing master (§1.4);
    - reading the screen buffer (§1.4);
    - 265 RM control calls (§2);
    - BAR0 mapping (§2);
    - register operations without the allow-list (§2).
  - **Recommended: false for every program.** The kernel and the driver's own kernel clients
    are the only privileged callers.
  - The alternative, uid 0, is every program today (§4.1), so it would make all of the above
    open to all.
  - Cost: NVIDIA's privileged control calls are unavailable to user tools. Which of the 265
    NVK, NVKMS or the display path need must be listed in R2's follow-up before M9.
- **S2. Who holds the display.**
  - **Recommended: the first opener of each display node is master,** as in Linux (§1.4).
    app_server opens it at start-up. No one else can take it: S1 makes `capable()` false, so
    only the former master's own process can `SET_MASTER` (`drm_auth.c:235-237`).
  - `BWindowScreen` and full-screen programs get a lease from app_server (§1.4; R8 §2.4).
  - This relies on app_server opening the node before any other program does. When it starts
    relative to other programs is set by `launch_daemon`'s configuration, which was not read
    for this note (§9). A program started earlier could take the display. If that is
    possible, it is accepted for now and recorded, until RenkuOS has a way to identify system
    servers.
  - NVKMS has the same first-come ownership (§2).
- **S3. High GPU priority** (`CAP_SYS_NICE`, §1.7). **Recommended:** `capable(CAP_SYS_NICE)`
  false. The master, app_server, may still use high priority through the `drm_is_current_master`
  path the code already has.
- **S4. No IOMMU.** **Recommended:**
  - proceed without one;
  - put all DMA address handling behind the shim's `dma_map_*` functions, so an IOMMU driver
    can be added later without touching the GPU drivers;
  - record an IOMMU for RenkuOS as a separate kernel project to propose. It is not a
    prerequisite here.
- **S5. Descriptors and teams.**
  - **Recommended:** the device descriptor (the render and display nodes) works only in the
    team that opened it, as radeon_hd does (§5.1).
  - Sharing descriptors (dma-buf, sync_file, lease) are made to be passed between teams
    (Decision 8b's Unix socket), and work in whichever team holds them.

## 8. The checklist

Each milestone and pull request is checked against this list. The pull request says which
items apply, and how each was met or tested.

- **C1. Arguments.**
  - Every ioctl argument is copied in with `IS_USER_ADDRESS` and `user_memcpy` before use,
    with its size from the kernel's own table.
  - Counts and sizes are bounded, and all size arithmetic is overflow-checked.
  - Reserved fields must be zero.
  - No user pointer is dereferenced.
- **C2. Handles.** Every handle is looked up in the caller's own table. There are no global
  names, and no handle from another open file or team is accepted.
- **C3. Imported checks kept.**
  - No shim turns a failure into success.
  - `capable()`, `os_is_administrator()` and similar answer as S1–S3 decided.
  - Unknown capabilities fail loudly.
  - Every stub is listed in the pull request with what it does.
- **C4. Memory to programs.**
  - Cleared before it is handed out.
  - Never `B_CLONEABLE_AREA`.
  - Mapped into a team only by the kernel, as `B_KERNEL_AREA`.
  - Read-only stays read-only for the GPU too (`userptr`, imported areas).
- **C5. GPU address spaces.**
  - One per open file.
  - Page tables written only by the kernel.
  - Every DMA address from memory the driver allocated and pinned, through the shim's DMA
    mapping functions.
- **C6. No registers to programs.** No register BAR, ROM or kernel shared state is mapped into
  a program. Display goes through ioctls (Decision 8).
- **C7. Display control.** Mode setting only for the master. Screen-buffer handles only for
  the master. Full-screen programs only through a lease.
- **C8. Cleanup.**
  - Closing the descriptor or killing the team frees everything once the GPU is done with it.
  - What the GPU might still use is leaked, never freed.
  - Tested by killing a probe mid-submission.
- **C9. Lifetime of mappings.** Memory stays allocated while any CPU mapping of it exists,
  including copies made by `fork()`. Tested with fork, free in the parent, and access in the
  child.
- **C10. Hangs and limits.**
  - A hung job is reset within the timeout.
  - A guilty context is refused afterwards.
  - Each open file has a memory limit.
  - Each team has a limit on its CPU mappings of GPU memory, over all of its open files, so
    opening the device again gives no more: by default 65,530 mappings, Linux's
    `DEFAULT_MAX_MAP_COUNT` (`linux-7.3 include/linux/mm.h:208-209`, checked at
    `mm/mmap.c:381`), and 64 GiB. The kernel driver settings file `gpu` may change them, read
    at boot, up to 16 times the default. That file is in the user's settings, which every
    program may write, as for every driver's settings; the cap is what still holds then. The
    first refusal for a team is logged. (The person's choice, 2026-12-20, replacing the
    per-client 16,384 from radeon_hd, after a game stopped there.)
  - Tested with a deliberately bad command buffer (M4).
- **C11. Failure paths tested.**
  - Each ioctl is tested with bad sizes, bad pointers (including kernel addresses), bad
    handles, another file's handles, and another team's descriptor.
  - Argument parsing and EDID parsing are fuzzed.
  - What was not tested is written down (AGENTS.md §9).
- **C12. Firmware.**
  - Only files from the pinned sources, with checksums recorded.
  - Loaded through the PSP (AMD) or the boot ROM chain (NVIDIA).
  - The loaded version is logged.
- **C13. No debug interfaces in release builds.**
- **C14. Stack depth.** The deepest call path of imported code is measured, and bring-up runs
  with `DEBUG_KERNEL_STACKS`.
- **C15. A security note per feature.** Before kernel code for a feature is written, its
  research note says what a hostile program could do with it, against §6.3 (AGENTS.md §9).
- **C16. Reporting.** A security problem found in RenkuOS, or in imported code, is reported to
  the person privately, not in a public issue or pull request (AGENTS.md §9).

## 9. Not verified

- Whether a non-root team really can open a device read-write. Read from source (§4.1); the
  machine has no other user to test with.
- What `fork()` does to a driver's physical-memory mapping in the child (§4.2, §5.1): copied
  pages, a shared device cache, or a fault. To be tested for C9 before M3.
  *Read 2026-12-13, not run:* `vm_copy_area` copies every area, `B_KERNEL_AREA` included
  (`team.cpp:2281-2302`, `vm.cpp:3021`). A `B_SHARED_AREA` copy maps the same device cache
  without page table entries, and a device cache has no fault handler
  (`VMCache.cpp:1445-1448`, called at `vm.cpp:4180`), so the child faults on touch. A
  private copy becomes copy-on-write in both teams (`vm.cpp:3147-3148`), so the parent's
  writes would go to anonymous pages, not the device: a driver's mappings must be
  `B_SHARED_AREA`.
- That Nova's description of NVIDIA's signature chain holds for Ada (§1.9).
- Whether AMD's PSP or NVIDIA's boot ROM refuse older, still-signed firmware (§1.9).
- Whether "direct" firmware loading works on GFX12 at all, and whether anything verifies it.
  The design never uses it.
- Which of NVIDIA's 265 privileged control calls NVK, NVKMS or the display path need (S1).
- The stack depth of amdgpu's display code (T15). *Measured 2026-12-13, frames only:* every
  ported file built with RenkuOS's compiler and jam's flags plus `-fstack-usage` (the build
  VM, hrev60072+2416). The largest frame is 1,488 bytes (`dml32_recalculate`,
  `display_mode_vba_32.c:39`); on this card's DCN 4.01 path the largest are 912, 800 and
  784 bytes (`dml2_core_dcn5_funcs_populate_programming`,
  `dml2_core_calcs_mode_programming_ex`, `dml21_mode_check_and_programming`). The depth of
  whole call chains is not measured, so whether the deepest path fits in 16 KiB is still
  open. RenkuOS has no guard page unless built with `DEBUG_KERNEL_STACKS`
  (`headers/private/kernel/kernel.h:76-80`): the machine session can use a test kernel
  built with it (C14).
- Whether `launch_daemon` starts app_server before any program that could open the display
  node (S2). Its configuration is not in this note's sources.

## Licences of the sources drawn on

As each file's header says:

- **Linux:**
  - MIT-style permission notices: `drm_ioctl.c`, `drm_auth.c`, `drm_gem.c`, `drm_file.c`,
    `drm_edid.c`, `drm_syncobj.c`, `drm_framebuffer.c`, `include/drm/drm_ioctl.h`, and
    amdgpu's files;
  - `GPL-2.0 OR MIT`: `drm_vma_manager.c` and `ttm_pool.c`;
  - `GPL-2.0-or-later`: `drm_lease.c`;
  - GPL-2.0: `include/linux/uaccess.h`, `slab.h` and `nospec.h`;
  - the Nova documents: `GPL-2.0+ OR MIT` (`fwsec.rst:1`).
- **NVIDIA's open kernel modules:** MIT, in the files cited (for example
  `kernel-open/nvidia/nv-mmap.c`, `src/nvidia/src/kernel/rmapi/control.c`).
- **OpenBSD:**
  - `kern_pledge.c`: ISC-style;
  - `capability.h`: public domain (`:1`).
- **FreeBSD's linuxkpi** `capability.h`: BSD-2-Clause.
- **RenkuOS/Source:** MIT, with NewOS-licensed parts in `vm.cpp` and `devfs.cpp`.
- **radeon_hd's render node:** MIT (`render_node.cpp:1-4`).
- **atomozero's driver:** MIT, and its ported `pvr_stream.cpp` is `GPL-2.0-only OR MIT`.

Nothing in this note is code, but the licences matter for what the shim may copy (D3,
R4 §10). Its `array_index_nospec` and `copy_from_user` must be written fresh, not copied from
the GPL-2.0 headers.
