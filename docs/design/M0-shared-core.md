# M0. The shared GPU core: design and security

**What M0 builds** ([ARCHITECTURE.md](../ARCHITECTURE.md) §5, §10.2): the first part of the
`generic/gpu` kernel module (Decision 4):

- firmware loading;
- the device node convention and the common first ioctl;
- a client per open descriptor, bound to the team that opened it;
- mapping memory into that team, and removing it again;
- floating point for kernel code (probe P4).

It also includes probe P2, which reads the RX 9060 XT's IP discovery table under RenkuOS.

**The gate:**

- a test driver loads a firmware file and maps a buffer into a probe program;
- the file found is named in the syslog;
- the mapping is gone after the probe is killed.

This note also sets the tests for R9's checklist items that M0 touches: C1–C5, C8, C9, C11,
C12, C13 and C15.

**Status: design, written 2026-12-04.** Nothing is built or run yet. Every fact is cited;
what is a choice of this design is said to be one. R9 §8 C15 asks for this note before the
code.

Sources, as pinned in [SOURCES.md](../SOURCES.md):

- `renkuos-source` at `c661e7e8` (hrev60072+2416; moved from `ba6f37a4` on 2026-12-12, §11);
- `linux-7.3` (sparse checkout widened for this note, SOURCES.md);
- `openbsd-src`, `open-gpu-kernel-modules-620.85.02`, `linux-firmware-20261124`.

The test machine runs an older nightly than this pin (§11).

## 0. In short

- **One kernel module, `generic/gpu/v1`,** loaded with `get_module` as the DPC module is. It
  holds only what every GPU driver repeats (R5 §3). Sync objects (M4) and area import (M6,
  M8) come later, in their own notes.
- **Firmware:**
  - Linux's name rule: no `..` path component.
  - The same four folders and order as kernel drivers. "Disable user add-ons" leaves only the
    system's packaged folder, exactly as for drivers.
  - Regular files only: checked before opening, and again on the open file, which is opened
    non-blocking so a FIFO can't hang a driver's start.
  - A size ceiling.
  - Each load is logged with its path, size and SHA-256 (C12).
  - The data is kept read-only in kernel memory.
- **Nodes:**
  - render nodes at `/dev/gpu/<driver>/<n>`;
  - display nodes at `/dev/graphics/<driver>_<bus><device><function>`, as radeon_hd names
    them.

  Both answer one common first ioctl, `B_DEVICE_OP_CODES_END + 0x6000`, a number no RenkuOS
  driver uses.
- **Clients are bound to the opening team by ID and by the team's serial number** (S5).
  Team IDs are reused after a wrap; serial numbers are not. A descriptor inherited across
  `fork()`, or passed to another team, is refused.
- **Mappings into a team** are made only by the kernel:
  - always `B_KERNEL_AREA`, never `B_CLONEABLE_AREA`, never executable, at a randomised
    address;
  - system memory as a clone of the driver's kernel area. The clone holds a reference to the
    pages' cache, so pages can't be reused while any mapping exists, including a `fork()`
    child's copy (C9);
  - device memory (VRAM) always `B_SHARED_AREA`. Then a `fork()` child's copy has no pages
    and faults if touched. Without it, `fork()` silently replaces the mapping with ordinary
    pages, in the parent too (§6.2).
- **Floating point:** the module's `fpu_begin` saves the caller's SSE and x87 control state
  and loads the kernel default; `fpu_end` restores it. A syscall runs kernel code with the
  calling program's control state, so kernel floating-point code must not depend on it
  (§7). P4 tests this under load.
- **P2 reads the table the way amdgpu does on bare metal:** through the `MM_INDEX`/`MM_DATA`
  register pair, not BAR0. That corrects R3 §6 (§8). It writes no register except those two
  index registers, and checks the table's signature, size and checksums before reading it.
- **The test machine has to run the same commit the add-ons are built from,** because the
  module uses private kernel structures, and the pin carries `fork()` and `exec()` fixes this
  design relies on (§11).

## 1. Scope

| In M0 | Later, with its own note |
|---|---|
| firmware loading | sync objects (M4) |
| node convention, common first ioctl | area import (M6, M8) |
| client and team binding | the K1 compatibility layer's own ioctls (M1, M3) |
| mapping into a team, unmapping, cleanup | a speculation-safe index helper (M1; Linux's `array_index_nospec`, R9 §4.3) |
| floating point for kernel code (P4) | DMA mapping behind one function (S4, M1) |
| P2 | |

**M0 indexes no array with a value from a program.** The test driver finds a buffer by
comparing handles, not by using a handle as an index. So no speculation-safe index helper is
needed yet. Every later table indexed by a program's value needs one (R9 §4.3, C1).

## 2. The module

- **A generic module, as `dpc` is:**
  - a `module_info` with `std_ops` (`renkuos-source/headers/os/drivers/module.h:17-21`);
  - the name `B_DPC_MODULE_NAME`, `"generic/dpc/v1"` (`headers/os/drivers/dpc.h:16`);
  - built with `KernelAddon` (`src/add-ons/kernel/generic/dpc/Jamfile`).

  A driver takes it with `get_module` (`module.h:46`) in `init_driver`, and releases it in
  `uninit_driver`.
- **Name: `generic/gpu/v1`.** It is a choice of this design. The version suffix changes when
  the interface does.
- **Where the module is loaded from:** the kernel searches the user's non-packaged add-ons
  first and the system's packaged add-ons last (`src/system/kernel/module.cpp:338-345`). With
  "Disable user add-ons", only the system folder is used (`:349`, `:633`). So a test build
  in `~/config/non-packaged/add-ons/kernel/generic/` is found first, and safe mode takes it
  out.
- **The interface, as a sketch.** Names and fields are settled when the pull request is
  written:

  | Function | Does |
  |---|---|
  | `request_firmware(name, flags, &fw)` / `release_firmware(fw)` | §3 |
  | `client_create(&client)` / `client_check(client)` / `client_close(client)` / `client_free(client)` | §5 |
  | `map_area(client, area, protection, &address, &mapping)` | maps a driver's kernel area into the client's team (§6.1) |
  | `map_physical(client, physical, size, memoryType, protection, &address, &mapping)` | maps device memory into the client's team (§6.2) |
  | `unmap(client, mapping)` | §6.3 |
  | `copy_in(kernel, user, length, expected)` / `copy_out(user, kernel, length, expected)` | C1: exact length, `IS_USER_ADDRESS` on both ends, no wrap, `user_memcpy`, `B_BAD_ADDRESS` (radeon_hd's `check_user_buffer`, `src/add-ons/kernel/drivers/graphics/radeon_hd/render_node.cpp:501-511`) |
  | `common_ioctl(device, op, buffer, length)` | §4 |
  | `fpu_begin(&state)` / `fpu_end(&state)` | §7 |

- **Headers:** the kernel interface and the common ioctl's structure need a home under
  `headers/private/`. radeon_hd puts its userland interface in
  `headers/private/graphics/radeon_hd/`, and idumych's Mesa branch includes it from there.
  The exact folder is settled with RenkuOS's reviewers.

## 3. Firmware loading

### 3.1 What the drivers ask for

- **amdgpu** calls `request_firmware`, `firmware_request_nowarn`,
  `request_firmware_direct` and `release_firmware`. That is P1's symbol list (R3 §8). It
  makes no asynchronous request.
- **NVIDIA's RM** calls `nv_get_firmware`, which is `request_firmware` with a path under
  `/lib/firmware` (`open-gpu-kernel-modules-620.85.02/kernel-open/nvidia/nv.c:4310-4332`),
  and `nv_put_firmware` (`:4334-4338`).
- **Linux's variants differ only in warnings and fallbacks:**
  - `firmware_request_nowarn` is silent when the file is missing
    (`linux-7.3/drivers/base/firmware_loader/main.c:968-980`);
  - `request_firmware_direct` also skips the user-space helper (`:995-1005`).

  RenkuOS has no helper, so the module needs one flag: optional (no warning if missing).
- **Linux's `struct firmware`** is a size and a data pointer (`include/linux/firmware.h:13-19`).

### 3.2 Names

- **Linux refuses names with a `..` path component** (`main.c:844-860`). Its reason: drivers
  build names from device-supplied strings (`:845-849`). Its check
  (`include/linux/fs.h:2947-2956`) is GPL-2.0, so the module's check is written fresh with
  the same behaviour: `..` alone, at the start, between slashes or at the end.
- **Linux refuses an empty name** (`main.c:838-841`).
- **This design also refuses a name starting with `/`.** Linux joins every name onto a base
  folder with a slash (`:530-532`), so an absolute name can't leave it there either. The module
  refuses it outright instead.
- **Path length:** the joined path must fit, or the load fails, as Linux does
  (`main.c:530-536`) and radeon_hd does (`radeon_hd/gfx8/Gpu.cpp:222-225`).

### 3.3 Where files are looked for

- **Linux:** a path given on the command line, then `/lib/firmware/updates`, then
  `/lib/firmware`, each also under the kernel version (`main.c:471-480`).
- **radeon_hd:** the system's non-packaged folder, the user's non-packaged folder, then the
  system's packaged folder (`gfx8/Gpu.cpp:213-217`).
- **This design: the same four folders, in the same order, as kernel drivers:**
  1. the user's non-packaged folder;
  2. the user's packaged folder;
  3. the system's non-packaged folder;
  4. the system's packaged folder.

  Kernel drivers use this order (`src/system/kernel/device_manager/legacy_drivers.cpp:252-257`),
  each folder followed by `data/firmware/`. The folders come from the kernel's
  `find_directory` (built into the kernel, `src/system/kernel/lib/Jamfile:23`;
  `headers/os/storage/FindDirectory.h:31`, `:50`, `:72`, `:81`).
- **"Disable user add-ons" leaves only the system's packaged folder,** as it does for drivers
  (`legacy_drivers.cpp:950`, `:956`). So the safe-mode recovery that removes a test driver also
  removes test firmware.
- **Why the user's folders may override the system's:** any program can already install a
  kernel add-on there (R9 §4.1), so a firmware folder there grants nothing new. The log line
  says which folder the file came from (§3.6), so a test report shows a non-packaged file.
  A5 (firmware files, R9 §6.2) is answered by the GPU's own signature checks and the pinned
  sources (R9 §1.9, C12), not by the search order.

### 3.4 Opening and reading

- **The kernel's `open()` resolves paths in the kernel team's I/O context,** not the calling
  program's (`headers/private/kernel/fs/fd.h:114-121`; `_kern_open`,
  `src/system/kernel/fs/vfs.cpp:8589-8598`). So a program's root or working folder can't
  move a firmware lookup. radeon_hd's comment says the same (`gfx8/Gpu.cpp:210-212`).
- **Symbolic links are followed.** linux-firmware's install makes them:
  - its install script creates every `Link:` entry in `WHENCE` as a link
    (`linux-firmware-20261124/copy-firmware.sh:172-196`);
  - `WHENCE` has 4 for `amdgpu/` and 180 for `nvidia/` (`grep -c`).

  Linux doesn't look at link targets either (`main.c:851-852`). OpenBSD follows none for the
  last component (`openbsd-src/sys/dev/firmload.c:54`), but it reads from a single folder of
  its own.
- **Regular files only, checked twice:**
  - `stat` (following links) before opening. A device node is never opened: opening one
    runs its driver's open hook.
  - The open itself is `O_RDONLY | O_NONBLOCK`. A FIFO opened read-only without
    `O_NONBLOCK` waits for a writer (`src/system/kernel/fs/fifo.cpp:848-861`), which would
    hang the driver's start.
  - `fstat` on the open file must show a regular file, with the same device and node as the
    `stat`.

  OpenBSD requires a regular file of non-zero size (`firmload.c:78-81`). Linux's file-type
  check is in `fs/kernel_read_file.c`, which is not in this checkout.
- **Size:**
  - zero bytes is refused (OpenBSD, `firmload.c:78`);
  - above a ceiling is refused. OpenBSD's ceiling is 24 MiB (`openbsd-src/sys/sys/device.h:241`),
    Linux's `INT_MAX` (`main.c:500`).
  - NVIDIA's GSP image for 570.144 is 63,571,696 bytes
    (`linux-firmware-20261124/nvidia/ga102/gsp/gsp-570.144.bin`).
  - **This design: 128 MiB.** The 620.85.02 image's size is not measured (§12). The ceiling is
    checked against it before M9.
- **The read** fills exactly the size `fstat` gave. A short read, or an error, fails the
  load.
- **Memory:** a kernel area, `B_FULL_LOCK`, made `B_KERNEL_READ_AREA` only once the read is
  done. A stray kernel write then faults instead of changing the firmware. Path buffers are
  on the heap, not the 16 KiB kernel stack (R9 §4.4).

### 3.5 What the driver must still do

The loader checks the file, not its contents. A driver parses firmware headers as untrusted
data:

- radeon_hd checks the header sizes against the file (`gfx8/Gpu.cpp:236-258`);
- amdgpu's own header checks stay in place under K1 (C3).

The GPU checks signatures itself (R9 §1.9).

### 3.6 The log line

Every load logs:

- the name;
- the full path found, and so the folder;
- the size;
- the file's SHA-256.

**The SHA-256 lets a report compare the loaded file with the pinned source's checksum**
(C12). RenkuOS has an MIT SHA-256 in libroot (`src/system/libroot/posix/crypt/SHA256.cpp:1-4`,
built at `crypt/Jamfile:23`), which the module can build in. Hashing the 64 MB GSP image at
start-up costs time. That is not measured; if it matters, hashing becomes a debug option
before M9.

A missing optional file logs nothing (Linux's `FW_OPT_NO_WARN`, `main.c:554-562`).

### 3.7 As built (part 2)

Settled while writing the module's second part, at `ba6f37a4`:

- **The interface:** `request_firmware(name, flags, &firmware)` hands out a
  `const gpu_firmware*` (data, size, SHA-256); `release_firmware()` frees it. The one flag is
  `GPU_FIRMWARE_OPTIONAL`. The ceiling is `GPU_FIRMWARE_MAX_SIZE`, 128 MiB (§3.4).
- **A refused file doesn't end the search.** Linux logs a failed read and tries the next
  folder (`linux-7.3/drivers/base/firmware_loader/main.c:554-565`); a path too long for a
  folder ends the search (`:533-536`). The module does the same. A bad file in a user folder
  therefore falls through to the system's file, and the log shows the refusal. If no folder
  has a usable file, the first refusal is returned, otherwise `B_ENTRY_NOT_FOUND`.
- **Refusals are logged even for an optional file.** Only a missing file is silent (§3.6).
  Linux's `FW_OPT_NO_WARN` silences both (`main.c:554-562`); a FIFO or device node in a
  firmware folder is unusual enough to be worth a line.
- **Return codes:** a bad name, an unknown flag: `B_BAD_VALUE`; not a regular file:
  `B_BAD_TYPE`; empty: `B_BAD_DATA`; over the ceiling: `B_FILE_TOO_LARGE`; a different node
  at `fstat` than at `stat`: `B_BUSY`; a short read: `B_IO_ERROR`; path too long:
  `B_NAME_TOO_LONG`.
- **The calls used** are those other drivers already make from the kernel:
  - `find_directory` (brcmfmac, `src/add-ons/kernel/drivers/network/wlan/brcmfmac/brcmf.cpp:1127`);
  - `open`, `fstat` and `read` (radeon_hd, `gfx8/Gpu.cpp:153-181`).

  `stat` is the same `kernel_lib_posix.o` file as `fstat` (`src/system/kernel/lib/Jamfile`,
  `stat.c`; `src/system/libroot/posix/sys/stat.c:29-49`). The built module imports
  `stat@KERNEL_1_ALPHA1`, `fstat@KERNEL_1_ALPHA1` and `find_directory@KERNEL_1_ALPHA5`. The
  hrev60072+1826 kernel exports all three at those versions (`readelf --dyn-syms`).
- **In kernel mode, `find_directory` puts the user folders under `/boot/home`.**
  `get_user_home_path` skips the password database and `HOME` in the kernel
  (`src/system/libroot/os/find_directory.cpp:236-264`).
- **The safe-mode check** is `get_safemode_boolean(B_SAFEMODE_DISABLE_USER_ADD_ONS, false)`,
  as add-ons already call it (`src/add-ons/kernel/generic/bios/bios.cpp:354`).
- **Read-only memory works against the kernel itself.** The kernel's `set_area_protection`
  passes `kernel = true` (`src/system/kernel/vm/vm.cpp:5977-5981`), which is allowed on
  kernel areas (`:3516-3525`), and rewrites the mappings with `ProtectArea` (`:3639-3657`).
  CR0.WP is set on every CPU (`src/system/kernel/arch/x86/arch_cpu.cpp:1436-1438`), so a
  kernel write to a read-only page faults.
- **SHA-256:** libroot's `SHA256.cpp` is built into the module with `SEARCH on
  [ FGristFiles SHA256.cpp ]`, as libppp builds another folder's file
  (`src/add-ons/kernel/network/ppp/shared/libppp/Jamfile:22`). No other kernel add-on builds
  it in yet. It is integer code, and the module stays `-mgeneral-regs-only`: the only x87 or
  SSE instructions in the built module are `fpu_begin`'s and `fpu_end`'s (`objdump -d`).

## 4. Device nodes and the common first ioctl

- **Render nodes: `/dev/gpu/<driver>/<n>`,** as radeon_hd publishes them
  (`src/add-ons/kernel/drivers/graphics/radeon_hd/driver.cpp:913`). They are never under
  `/dev/graphics/`, where app_server would try them as displays (R4 §8).
- **Display nodes: `/dev/graphics/<driver>_<bus><device><function>`,** as radeon_hd names its
  display node (`driver.cpp:875`). One per card (R8 §10.1). This is the node app_server opens,
  and S2's first opener holds it.
- **A driver publishes no display node until its accelerant exists** (M2). This is a choice of
  this design: app_server opens the first `/dev/graphics` device whose accelerant loads
  (R8 §1.2), so until then it keeps the firmware framebuffer.
- **NVIDIA's RM** has a control node and a node per GPU on Linux. Under this convention they
  become `/dev/gpu/nvidia/…`. They are named in M9's note.
- **How a driver is loaded:**
  - a legacy driver's binary goes in `drivers/bin`, with a link under `drivers/dev/<path>`;
  - opening `/dev/<path>` probes the drivers linked there (`legacy_drivers.cpp:1499-1534`);
  - the `bin` folders are watched (`:1507-1529`), so a test driver can be added without a
    reboot.
- **The common first ioctl: `GPU_GET_DEVICE_INFO`, `B_DEVICE_OP_CODES_END + 0x6000`.**
  - `B_DEVICE_OP_CODES_END` is 9999 (`headers/os/drivers/Drivers.h:124`).
  - Offsets in use: small numbers, `0x100`, `0x120`, `0x1000` (radeon_hd,
    `headers/private/graphics/radeon_hd/radeon_gpu.h:48`), `0x4248`, `0x5300`, 10001, 20001,
    20101 and `0xFFFF`; also `0x5000` in atomozero's driver (R5 §2). Found by searching
    `headers` and `src`.
  - The `0x6000` block is free.
- **The structure, as a sketch:**
  - the common interface's version;
  - the driver's name, and its own interface version;
  - the node's kind (render or display);
  - the bus (PCI, or none for a platform device);
  - vendor, device, subsystem vendor, subsystem and revision;
  - PCI domain, bus, device and function;
  - the interface the node's other ioctls speak (added 2026-12-13, in the byte that was
    `reserved1`, so the layout is unchanged): `GPU_INTERFACE_OWN` (0, the driver's own) or
    `GPU_INTERFACE_DRM` (1, Linux's DRM ioctls). A driver that leaves it zero is never taken
    for a DRM one;
  - reserved fields.

  This is what libdrm's RenkuOS branch needs in place of sysfs and device numbers
  (ARCHITECTURE.md §3.2), and what R5 §3.1 lists.
- **The argument's length must equal the structure's** (C1, as radeon_hd does,
  `render_node.cpp:501-511`). A new version gets a new ioctl number, not a longer structure.
  The kernel's copy is zeroed before it is filled, so no padding carries kernel memory
  out (C1).
- **Every node answers it, render and display alike.** It carries only what a program could
  read with `listdev`. It is answered before the team check of §5, so a team holding a
  passed descriptor can still identify it. *A choice of this design; nothing else is
  answered before that check.*

## 5. Clients

### 5.1 One client per open descriptor

- **radeon_hd's model:** the client is created in the open hook, with the opening team
  recorded (`render_node.cpp:2334`), and every ioctl checks it (`:2508-2512`).
- **A team ID alone isn't enough:**
  - a team takes its main thread's ID (`src/system/kernel/team.cpp:1770`, `:2235`);
  - they wrap, and IDs not in use are reused (`thread.cpp:2576-2593`).

  A client can outlive its team: `fork()` shares the descriptor with the child, and a
  descriptor can be passed over a Unix socket (R4 §3). After a wrap, a new team with the old
  ID would pass the check.
- **The team's serial number closes that gap:**
  - every team gets a 64-bit `serial_number` when it is added to the table, and it doesn't
    change afterwards (`headers/private/kernel/thread_types.h:449`);
  - it comes from a counter that only increases
    (`src/system/kernel/TeamThreadTables.h:67-81`).

  **The client records both the ID and the serial number, and `client_check` compares
  both.** Holding a reference to the `Team` object instead would keep the team from being
  deleted (`team.cpp:524-533` puts the I/O context only in its destructor), so its own
  descriptors would never close.

### 5.2 Close and free

- **When a team dies:**
  - its address space is removed first (`team_delete_team`, `team.cpp:3511`);
  - its descriptors are closed only when the `Team` object is destroyed (`team.cpp:524-533`).

  So by the time the close and free hooks run, the team's mappings are already gone. The
  hooks must expect that (§6.3).
- **On `exec()`:** the team's areas are deleted (`team.cpp:2057`), but its descriptors stay
  unless opened `O_CLOEXEC`. radeon_hd's interface tells clients to open with it
  (`headers/private/graphics/radeon_hd/radeon_gpu.h:16-18`). A descriptor without it
  still works after `exec()`: same team, same serial. That is Linux's behaviour too.
- **The close and free hooks may run in another team** (the last holder of a passed
  descriptor). So every call names the client's team explicitly, never "the current team".

### 5.3 The descriptor and S5

| Who holds the descriptor | Ioctls |
|---|---|
| the team that opened it | all |
| the same team after `exec()` | all (as Linux) |
| a `fork()` child | refused, except §4's common ioctl |
| a team it was passed to | refused, except §4's common ioctl |

A child or receiver can only close it. Sharing goes through dma-buf, sync_file and lease
descriptors (S5), which come later.

## 6. Mapping memory into the client's team

### 6.1 System memory: a clone of the driver's kernel area

- **The driver allocates a kernel area, `B_FULL_LOCK`.** It is cleared unless
  `CREATE_AREA_DONT_CLEAR` is passed (`src/system/kernel/vm/vm.cpp:1902-1903`). The module
  never passes it (C4, T5).
- **`map_area` clones it into the client's team** with `vm_clone_area(team, …,
  kernel = true)`, as radeon_hd does (`render_node.cpp:1565-1567`):
  - protection `B_READ_AREA | B_WRITE_AREA | B_KERNEL_AREA`, or read-only;
  - never `B_EXECUTE_AREA`, never `B_CLONEABLE_AREA`;
  - at `B_RANDOMIZED_ANY_ADDRESS` (`headers/os/kernel/OS.h:86`).
- **What `B_KERNEL_AREA` stops** (`headers/private/system/vm_defs.h:26`), for the program
  that holds the mapping:
  - deleting it (`vm.cpp:3167`);
  - cloning it (`:2822`, `:2850`), from any team;
  - changing its protection (`:3515-3517`);
  - resizing it (`:5052-5053`);
  - transferring it (`:6003-6005`);
  - unmapping part of it (`:1277`).

  The program can only read and write it.
- **Why the pages can't be reused while a mapping exists:**
  - `vm_clone_area` marks source and clone `B_SHARED_AREA` (`vm.cpp:2825-2826`);
  - the clone takes a reference to the source's cache (`:2901-2905`);
  - deleting an area releases its own reference (`:3139-3140`).

  So if the driver frees its kernel area while a team still maps the clone, the pages stay
  with the cache until the last mapping goes. They are never handed to another allocation.
  That is C9 for system memory, by construction.
- **Rule for later milestones:** pages that were ever mapped into a team are freed only
  through their cache's references, never returned to a driver's own page pool. A pool such
  as TTM's (R5 §1), ported under K1, has to keep to this.

### 6.2 Device memory (VRAM)

- **`vm_map_physical_memory(team, …)` maps a physical range into a team**
  (`vm.cpp:2277-2383`) with a device cache.
  - Its default memory type is uncached unless the caller names one (`:2328-2333`).
  - The module requires the caller to name one: write-combined for VRAM, as radeon_hd does
    (`render_node.cpp:1554-1558`).
- **It must always be `B_SHARED_AREA`.** What `fork()` does to the area (`vm_copy_area`,
  `vm.cpp:3338-3478`; called for every area, `team.cpp:2291-2317`):
  - **Shared** (`vm.cpp:3369`): the child's copy uses the same device cache, with a reference
    (`:3457-3461`), and gets no page mappings. Touching it calls the cache's `Fault`
    (`:4510-4512`). The device cache doesn't override `Fault`, whose default returns
    `B_BAD_ADDRESS` (`VMCache.cpp:1472-1475`). So the child gets a fault in its own program.
    The kernel doesn't stop: the device cache's `Read`, which panics
    (`VMDeviceCache.cpp:24-29`), is never reached, because the default `StoreHasPage` is
    false (`VMCache.cpp:1411-1416`).
  - **Not shared:** the area is moved onto a new copy-on-write cache, and so is the parent's
    (`vm.cpp:3463-3471`). A later fault finds no page in the device cache
    (`fault_get_page`, `:4249-4283`) and inserts a fresh one. Parent and child then see
    ordinary memory in place of VRAM, without any error. This was read, not run.
  - radeon_hd sets `B_SHARED_AREA` for this reason, as its comment says
    (`render_node.cpp:1554-1558`).
- **The device cache holds no reference to VRAM.** So the driver deletes every team mapping
  of a VRAM range before it reuses the range (T7). It can: the program can't delete, clone
  or transfer the area (§6.1), and a `fork()` copy can't be used (above).

### 6.3 Unmapping, and teams that went away

- **`unmap` deletes the team's area with `vm_delete_area(team, area, true)`**
  (`vm.cpp:3147-3173`), and then forgets it.
- **The area may already be gone,** after `exec()` or the team's death (§5.2). radeon_hd
  checks, with `get_area_info`, that the area still exists, belongs to the client's team and
  is at the same address (`render_node.cpp:1533-1540`). The module does the same, and
  compares the size too.
- **Area IDs come from a 32-bit counter** (`src/system/kernel/vm/VMArea.cpp:21`, `:57`), so
  they aren't reused before it wraps. Together with the team, address and size check, a
  deleted mapping is never confused with another area.
- **`client_close` and `client_free` delete every mapping the client still has,** in the
  client's team.

### 6.4 Limits

- **Each client has a maximum number of mappings, and of mapped bytes** (T10). RenkuOS sets
  no per-team area limit that R4 found (R4 §12).
- **The numbers are a choice made when the module is written.** radeon_hd allows 16,384
  mappings and 256 MiB of GTT per client (R5 §2, §3.3). They are recorded with the pull request.
- **Changed 2026-12-20 (the person's choice): per team, 65,530, as Linux.** A game stopped at
  16,384. The limits now cover all of a team's clients, as `vm.max_map_count` covers a Linux
  process (`linux-7.3 include/linux/mm.h:208-209`, `mm/mmap.c:381`); the settings file `gpu`
  (`max_mappings`, `max_mapped_bytes`) may change them at boot, up to 16 times the default;
  the first refusal per team is logged. R9 C10 has the security side. Built in RenkuOS dev
  tree commit `32236250` ("gpu: limit mappings per team"), tested by `99dee6aa`.

### 6.5 As built (part 3)

Settled while writing the module's third part, at `ba6f37a4`:

- **The interface:** `map_area(client, kernelArea, protection, &address, &area, &mapping)`,
  `map_physical(client, physical, size, memoryType, protection, &address, &area, &mapping)`,
  `unmap(client, mapping)`, and `client_set_limits(client, maxMappings, maxBytes)`. The
  area is returned as well as the address, for the driver to pass to the program, as
  radeon_hd does (`render_node.cpp:1579-1581`).
- **Protection** is `B_READ_AREA`, with or without `B_WRITE_AREA`, and nothing else
  (`B_BAD_VALUE`). The module adds `B_KERNEL_AREA`, and for physical ranges
  `B_SHARED_AREA`.
- **Into the calling team only.** Both map calls run `client_check` first, so a mapping is
  always made in the client's own team, never through a passed or inherited descriptor.
- **`map_area` takes only a kernel area.** `get_area_info` must name the kernel team
  (`team_get_kernel_team_id`), so a driver bug can't clone one program's area into another.
- **`map_physical` requires a named memory type:** uncached, write-combining,
  write-through or write-back. With none, `vm_map_physical_memory` picks uncached unless an
  existing range overrides it (`vm.cpp:2328-2333`).
- **A mapping of RAM must use the RAM's own type, write-back.** Every physical mapping
  registers a memory-type range (`src/system/kernel/arch/x86/arch_vm.cpp:835-840`).
  - **A different type over a range of another type is refused,** and on a `KDEBUG` kernel
    it panics (`:592-597`). The kernel registers all RAM as write-back at boot (`:776-777`).
  - **Write-back ranges take no MTRR.** They are the default type and are skipped
    (`:495-497`). A write-back range inside write-back RAM merges with it (`:421-430`).
  - **Each mapping and unmapping still calls `set_mtrrs()`,** which rewrites the same MTRRs
    on every CPU, as every write-combined frame buffer mapping already does.
- **Limits:**
  - by default 16,384 mappings, radeon_hd's number (§6.4), and 64 GiB per client (since
    2026-12-20: per team, 65,530 mappings and 64 GiB, §6.4);
  - a driver sets its own in its open hook, from the card's memory sizes;
  - at a limit, mappings whose area is gone (after `exec()`) are forgotten first, so they
    don't count;
  - past a limit: `B_NO_MEMORY`.
- **Close and free both delete what is left.** Close sets the closed flag under the
  client's lock, and the map calls check it under the same lock, so no mapping is added
  after close. Free deletes any mapping an ioctl made before the close.
- **A stale mapping can't delete another area.** `vm_delete_area(team, area, true)` deletes
  only an area in that team's address space
  (`src/system/kernel/vm/VMAddressSpaceLocking.cpp:273-284`), and the module first checks
  the area's team, address and size.
- **The calls used:** `vm_clone_area`, `vm_map_physical_memory` and `vm_delete_area`, which
  radeon_hd already calls. The built module imports them from the kernel (`nm -u`).

## 7. Floating point in the kernel (P4)

- **amdgpu's display code needs it** (R8 §4). Linux brackets it with
  `kernel_fpu_begin`/`kernel_fpu_end`. On x86_64, `kernel_fpu_begin` loads `MXCSR_DEFAULT`
  (0x1f80) after saving the program's state (`linux-7.3/arch/x86/kernel/fpu/core.c:472-496`;
  `arch/x86/include/asm/fpu/api.h:34-48`; `asm/fpu/types.h:72`).
- **What RenkuOS x86_64 does:**
  - **A syscall saves no floating-point state on entry** (`x86_64_syscall_entry`,
    `src/system/kernel/arch/x86/64/interrupts.S:471-557`). On return it zeroes `xmm0`–`xmm15`
    (`:582`; the macro at `:120-138`). So kernel code in a syscall runs with the calling
    program's MXCSR and x87 control word.
  - **An interrupt from user mode saves the state** (`:359-367`), and does not reset the
    control registers either.
  - **An interrupt taken in kernel mode saves and restores the full state around its
    handler** (`:309-333`), and the reschedule that preempts a kernel thread happens inside
    it (R8 §4).
  - **A context switch keeps each thread's MXCSR and x87 control word:** it stores both
    before the switch and reloads them after, with `fninit` between
    (`headers/private/kernel/arch/x86/64/cpu.h:13-40`). *Correction to R8 §4,* which said the
    context switch doesn't touch floating-point state on x86_64. Its conclusion holds.
- **So `fpu_begin` must load the kernel default itself,** as Linux does:
  - it saves the caller's MXCSR and x87 environment (`stmxcsr`, `fnstenv`);
  - it loads the x87 defaults (`fninit`: control word 0x37f, flags cleared) and MXCSR 0x1f80
    (every exception masked, round to nearest);
  - `fpu_end` restores what was saved (`ldmxcsr`, `fldenv`).

  *Changed 2026-12-04, writing P4:* this note first said the x87 control word alone. Loading
  a control word that unmasks an exception whose flag is already set raises it, as RenkuOS's
  context switch notes (`headers/private/kernel/arch/x86/64/cpu.h:35-37`). The kernel's
  own x87 work sets flags, so restoring the control word alone could raise one in the
  kernel. Restoring the whole environment gives the caller back its control word and its
  flags exactly.

  It disables nothing: preemption and blocking keep the state, by the points above. It may not
  be called from an interrupt handler.
- **Without the reset,** amdgpu's display results would depend on a program's rounding mode,
  and a program's unmasked exceptions would be raised in the kernel.
- **P4:**
  1. A test kernel add-on runs a fixed double-precision workload (sums, products, divisions,
     square roots) between `fpu_begin` and `fpu_end`. It compares the results bit for bit
     with values computed in user space under the default MXCSR.
  2. It runs in several kernel threads at once for a set time, with sleeps, so they are
     preempted and block.
  3. At the same time:
     - one program per CPU runs its own floating-point loop and checks its results;
     - another program sets a non-default MXCSR (round toward zero, flush-to-zero, some
       exceptions unmasked), calls the add-on's ioctl over and over, and checks after each
       call that its MXCSR is unchanged.
  4. Network and disk traffic run alongside.
  5. A separate call reads, without computing, the MXCSR that the kernel sees on entry. It
     shows the caller's value.

  **Passes if:** no result differs in kernel or user space, the caller's MXCSR is restored
  each time, and the machine stays up. Three runs.

  **P4 runs no floating-point arithmetic without `fpu_begin`.** That is the case the reset
  exists for, and it isn't tried on the test machine.
- **P4 run, 2026-12-04 (done):** `probes/p4-kernel-fpu` (commit `1ffd844`), built on
  hrev60072+1745 and installed as a non-packaged driver on the RX 9060 XT machine
  (Ryzen 5 5600X, 12 threads) running that nightly. The GPU was not touched.
  - **What the add-on sees on entry:** the caller's values. A program that set MXCSR 0xff80
    and x87 control word 0x0c7f had them reported back unchanged from inside the ioctl,
    before `fpu_begin`. So the reset is needed, as the reading above says.
  - **The selftest passed on this CPU,** with the same results as on the build VM's CPU. Each
    non-default value alone (SSE and x87 rounding, flush-to-zero, denormals-are-zero, x87
    24-bit precision) changed 3 to 11 of the 72 results, so a leak of any of them would show.
  - **Three runs, each of two 2-minute phases,** all at once:
    - 8 kernel threads, sleeping inside the bracket now and then;
    - 12 user threads running the same workload;
    - two hostile programs calling the add-on: one with no sleep, one sleeping 1 ms inside
      the bracket;
    - a 256 MiB file written, synced and read back in a loop (17 to 21 passes a phase);
    - an ssh stream to the machine over Wi-Fi (about 83 MB a phase; not counted in the first).

    In the first phase the hostile programs set rounding toward zero, flush-to-zero,
    denormals-are-zero and x87 24-bit precision. In the second they also unmasked invalid and
    divide-by-zero, which the workload raises on purpose, so a leak would have panicked the
    kernel.
  - **Result:** all 24 checks passed (4 a phase), with no mismatch, no state error and no
    ioctl error. Totals over the six phases:
    - about 1.005 billion hostile calls with no sleep, and 604,096 with one;
    - 18.3 million kernel-thread iterations, 4.58 million of them sleeping inside the bracket;
    - 26.2 billion user-space iterations.

    No panic. The machine stayed up, with ssh and Wi-Fi working throughout (a DHCP renewal
    during the run succeeded). The add-on unloaded cleanly when it was removed.
  - **Seen by:** the agent, over ssh, in the programs' output and the syslog. The person at
    the machine watched its screen from run 1's second phase to the end, with the Pulse CPU
    monitor open: the screen stayed normal throughout.
  - **The load:** all 12 CPU threads busy for about 14 minutes in seven 2-minute blocks. CPU
    temperature was not read: RenkuOS showed no sensor for it. Later load tests are kept as
    short as their purpose needs (AGENTS.md §6).
  - **Not tested:** floating point in an interrupt handler (not allowed by the design);
    AVX state (the workload uses SSE2 and x87 only); NVIDIA's machine.

## 8. P2: the IP discovery table under RenkuOS

**Correction to R3 §6,** which said the table is read through BAR0. On bare metal amdgpu reads
it through registers:

- **The table sits 64 KiB below the top of VRAM** (`DISCOVERY_TMR_OFFSET`,
  `linux-7.3/drivers/gpu/drm/amd/amdgpu/amdgpu_discovery.h:29-30`). Its size is 10 KiB unless
  a register gives another (`amdgpu_discovery.c:321-356`).
- **VRAM's size in MiB comes from the register `RCC_CONFIG_MEMSIZE`** (`:142`, `:312-323`).
  All-ones means the card doesn't answer (`:313-314`).
- **amdgpu first polls `MP0_SMN_C2PMSG_33`** until the firmware's start-up is done
  (`:295-310`), for at most about two seconds.
- **It reads VRAM with `amdgpu_device_vram_access`** (`:343-346`, `:407-409`). Before the
  aperture is set up, that tries BAR0 only for an SR-IOV virtual function
  (`amdgpu_device.c:774-775`, `:835-840`). On bare metal it falls back to `MM_INDEX`,
  `MM_INDEX_HI` and `MM_DATA` (`:880-893`, `:717-752`). That means writing the address, with
  bit 31 set, to `MM_INDEX`, and reading `MM_DATA`.
- **The registers are in BAR5** for every card from Bonaire on (`amdgpu_device.c:3906-3907`).
  On the RX 9060 XT, BAR5 is 512 KiB (R4 §0). All four registers are inside it (`0xde3`,
  `0x16061`, `0x0`, `0x6`, `0x1`, as 32-bit word offsets).
- **The checks amdgpu makes:**
  - the signature `0x28211407` (`include/discovery.h:28`; `amdgpu_discovery.c:737-742`);
  - a 16-bit byte-sum checksum over the binary (`:461-470`, `:744-756`);
  - then a check of each table (`:758-762`).

**The probe:**

- **A legacy test driver,** linked under `drivers/dev/misc`. It finds `1002:7590`, reserves the
  PCI device (`reserve_device`, `headers/os/drivers/PCI.h:159`;
  `src/add-ons/kernel/bus_managers/pci/pci.cpp:203-283`), and gives up if another driver
  holds it. No RenkuOS graphics driver reserves it: the `framebuffer` and `vesa` drivers don't
  call `reserve_device` (searched).
- **It gives up if memory decoding is off** in the PCI command register. It never turns it
  on.
- **It maps BAR5 into the kernel only, uncached,** and deletes the mapping when done.
- **It does what amdgpu does, and nothing more:**
  - poll `C2PMSG_33`, with a limit;
  - read `RCC_CONFIG_MEMSIZE`;
  - read the table into a kernel buffer through `MM_INDEX`/`MM_DATA`;
  - if the signature isn't at the default offset, read the offset and size from
    `DRIVER_SCRATCH_0..2`, as amdgpu does (`amdgpu_discovery.c:343-358`). amdgpu takes that
    size unbounded; the probe refuses one over 64 KiB, unaligned, or past the end of VRAM.
    (Added 2026-12-04, while writing the probe.)

  **The only writes are to `MM_INDEX` and `MM_INDEX_HI`.**
- **The code is in `probes/p2-ip-discovery/`,** built on RenkuOS with the makefile engine
  against `+1745`'s public headers. The engine adds no kernel code-generation flags for
  x86_64 drivers, so the Makefile sets the kernel's own (`-mno-red-zone` and the rest,
  `build/jam/ArchitectureRules:360-365`, `:449-455`), plus `-mgeneral-regs-only`.
- **The table is untrusted input:**
  - the probe checks the binary's stated size against the buffer before the checksum;
  - every offset is checked before a header is read.
- **It logs** the IP blocks (hw_id, version, instances, harvest), and publishes no device. A
  program never sees the registers or the table (C6).
- **It passes if** the log matches R3 §1.3's table, read under Linux on the same card, in
  three runs.

## 9. Threats and answers

Against R9 §6.3 and §8. "C" items are R9's checklist.

| Part | What a hostile program (or file) could try | Answer |
|---|---|---|
| firmware names | `..` or an absolute name, from a driver building names out of device data | refused (§3.2); C3 keeps Linux's rule |
| firmware files | a FIFO or device node in a firmware folder, to hang or reach a driver; a huge file | `stat`, non-blocking open, `fstat`, same node; size ceiling (§3.4) |
| firmware contents | a replaced or older file (A5) | user folders need what an add-on install needs (R9 §4.1); logged with SHA-256 (C12); GPU signature checks (R9 §1.9); drivers parse headers as untrusted (§3.5) |
| firmware buffer | a stray kernel write | read-only after loading (§3.4) |
| common ioctl | a wrong length or pointer; reading kernel memory through padding | exact length, `copy_out` checks (C1); zeroed before filling (§4) |
| descriptors | using a descriptor inherited by `fork()`, passed over a socket, or after a team-ID wrap (T6, S5) | team ID and serial number checked on every ioctl (§5) |
| mappings | deleting, cloning, reprotecting, resizing or transferring a mapping (T4, T6) | `B_KERNEL_AREA`; never cloneable or executable (C4, §6.1) |
| mappings after free | keeping access after the driver freed the memory, through a `fork()` copy (T7, C9) | system memory: cache references (§6.1); VRAM: shared device cache, the child faults, and the parent's mapping is deleted before reuse (§6.2) |
| stale memory | reading another program's old data (T5) | areas are cleared; `CREATE_AREA_DONT_CLEAR` never passed (§6.1, C4) |
| many mappings | exhausting kernel memory (T10) | per-client limits (§6.4) |
| team death | leaving mappings or bookkeeping behind (T11) | close and free delete everything; the areas were already gone with the address space (§5.2, §6.3) |
| floating point | changing the kernel's results, or raising exceptions in the kernel, through the program's MXCSR | `fpu_begin` loads the default; `fpu_end` restores the program's (§7) |
| P2 | (no program reaches it) | kernel only; no device published; two index registers written; table checked before parsing (§8) |
| test-only ioctls | the test driver's "load this firmware name" and buffer calls | built only for tests, never packaged (C13) |

## 10. Tests

**Run on:** the RX 9060 XT machine, at the nightly that matches the build (§11). Three runs
each, as every gate requires (ARCHITECTURE.md §10). Each result says what was run, the build,
and what was seen (AGENTS.md §5).

**The test driver** (`/dev/gpu/m0test/0`, test-only) uses the module for everything:

- a firmware load by name, which returns size and SHA-256 but never the contents;
- buffer create, map, unmap and free, on system memory;
- the same on a "device" range: pages of a contiguous kernel area mapped with `map_physical`
  as write-back, the same memory type as the kernel's own mapping, so no page is mapped with
  two types;
- live counts: the module's clients, mappings and loaded firmware.

**The gate:**

1. A firmware file from the pinned linux-firmware (an `amdgpu/` file of R3 §2.3) is put in the
   user's non-packaged firmware folder. A load logs its path, size and SHA-256. The SHA-256
   matches `sha256sum` of the pinned file.
2. A probe maps a buffer, writes, reads back, and is killed with the mapping in place. The
   driver's counts, read through a fresh descriptor, return to where they started, and the
   syslog shows the client freed.

**Failure paths** (C11):

- firmware names: empty, `..` in each position, absolute, too long, missing (plain and
  optional), a folder, a FIFO, a link to a device node, an empty file, one over the ceiling;
- ioctls: every length but the right one; null, unaligned, kernel and wrapping pointers;
  unknown handles; another descriptor's handles;
- a descriptor used by a `fork()` child, and one passed over a Unix socket: refused, except
  the common ioctl;
- **`fork()` (C9):** map both kinds, fork, free in the parent, then touch in the child. Expected:
  - system memory: the child still reads the old data, and the pages aren't reused while it
    lives;
  - device range: the child faults and the kernel stays up;
- `exec()` with and without `O_CLOEXEC`: mappings gone, the descriptor still works only
  without it;
- killing a probe while another thread of it is inside an ioctl.

**Third part, mappings, run 2026-12-04 (done):**
- **What is built:** §6.5. The test driver gains buffers per descriptor:
  - system memory: a `B_FULL_LOCK` kernel area, mapped with `map_area`;
  - "device" memory: a `B_CONTIGUOUS` kernel area, mapped with `map_physical` as write-back,
    the type of the kernel's own mapping. It stands in for VRAM; the GPU is not used.

  Ops create, map, unmap, free, read and write a value from the kernel side, and set the
  limits.
- **What the probe checks** (33 checks, run with part 1's 27 and part 2's 24):
  - for both kinds:
    - the program's writes reach the kernel, and the kernel's reach the program;
    - the area is the team's, `B_KERNEL_AREA`, not executable or cloneable;
    - the program can't clone, delete, reprotect, resize, `munmap` or `mprotect` it;
    - unmapping deletes it;
    - a read-only mapping reads, and a write faults, caught in the program;
  - bad sizes and kinds, every protection but read and read-write, mapping twice, unmapping
    twice, offsets outside the buffer, unknown and freed handles, another descriptor's
    handle, wrong lengths and NULL;
  - the count limit and the size limit, for both kinds;
  - close: the areas are gone;
  - C9: the parent frees both kinds after `fork()`, then fills fresh memory of both kinds.
    The child must still read the old system memory, and its device mapping must fault;
  - the gate: a child maps both kinds, writes and reads back, and is killed. Its client and
    mappings must be freed;
  - `exec()`: the area is gone in the new image, the descriptor still unmaps and maps.
- **Not covered:**
  - transferring a mapping (`_kern_transfer_area` is a private call; the refusal is read
    at `vm.cpp:6003-6005`);
  - the non-shared device case of §6.2, which the module never creates;
  - real VRAM through a BAR, which waits for a driver (M1).
- **The run:** the module, the test driver and the probe at `ba6f37a4` (GCC 13.3), installed
  non-packaged on the RX 9060 XT machine at hrev60072+1826, with part 2's firmware file in
  place. Three runs, 10 s apart.
- **Result: 84 of 84 in each run.** In each, the fork child read the old system memory
  unchanged after the parent had freed it and filled fresh memory, and its device mapping
  faulted, caught in the child.
- **Syslog:**
  - each tampering attempt was refused and logged by the kernel (`vm_unmap_address_range`,
    `vm_set_area_protection`, `vm_resize_area` on "kernel area");
  - the read-only write fault;
  - the same three handled `user_memcpy` faults per run as in part 1;
  - 10 "client … freed" lines per run;
  - no memory-type, MTRR or overlap message, and no panic. The driver and the module
    unloaded on removal and reported nothing left.
- **Seen by:** the agent, over ssh, in the probe's output and the syslog; the person at the
  machine watched the screen, and nothing on it changed during the runs. The machine stayed
  up throughout.
- **Load:** the GPU was not touched. Buffers were 64 KiB; each run also wrote and deleted
  part 2's 128 MiB file; the runs took a few seconds each.
- **Afterwards** every file the test added was removed.

**"Disable user add-ons"** (§3.3) needs a boot from the boot menu by the person at the machine,
so it is asked for separately, or recorded as not tested.

**P2 and P4** as in §8 and §7.

**First part run, 2026-12-04 (done):**
- **What ran:** the module's first part (clients, `copy_in`/`copy_out`, `GPU_GET_DEVICE_INFO`,
  `fpu_begin`/`fpu_end`). With it ran the test driver `gpu_m0test` and the probe
  `gpu_m0probe` (`src/tests/add-ons/kernel/drivers/gpu/`). All three were built at
  `ba6f37a4` with GCC 13.3 (§11), and installed non-packaged on the RX 9060 XT machine
  running hrev60072+1826, the same commit.
- **What was checked:** 27 checks:
  - the common ioctl's fields, with its unused bytes zero;
  - wrong lengths (0, one short, one over, `SIZE_MAX`): `B_BAD_VALUE`;
  - NULL, below userland, a kernel address, past the top of userland, unmapped, read-only,
    and a range running into an unmapped page: `B_BAD_ADDRESS`;
  - an unaligned argument works;
  - an unknown op;
  - a `fork()` child, and a team given the descriptor over a Unix socket (`SCM_RIGHTS`):
    `B_NOT_ALLOWED`, except `GPU_GET_DEVICE_INFO`, while their own new descriptors work;
  - `exec()`: a descriptor without `O_CLOEXEC` still works, one with it is gone;
  - client counts return to where they started after close, after a `SIGKILL`, and after a
    `SIGKILL` while a thread sleeps inside an ioctl (the team died within 2 s).
- **Result:**
  - The first three runs failed one check: an unknown op reaches the program as `ENOTTY`,
    because `fd_ioctl` turns `B_DEV_INVALID_IOCTL` into it
    (`src/system/kernel/fs/fd.cpp:563-564`). The test expected the wrong code; it was fixed.
  - Three more runs then passed 27 of 27.
- **Syslog:** no panic. Each run logged the three kernel `user_memcpy` faults that its
  bad-pointer checks cause, each answered with an error, and 7 "client … freed" lines. The
  driver unloaded when it was removed.
- **Seen by:** the agent, over ssh, in the probe's output and the syslog. The screen was not
  watched.
- **Not tested yet:** firmware loading and mappings (not written yet); `fpu_begin`/`fpu_end`
  through the module (the same code as P4, run there); "Disable user add-ons".

**Second part, firmware loading, run 2026-12-04 (done):**
- **What is built:** `request_firmware`/`release_firmware` (§3.7). The test driver gains
  `M0TEST_FIRMWARE`, which loads a file and reports its size, SHA-256 and area protection,
  never its contents. Built at `ba6f37a4` with GCC 13.3.
- **The gate's file:** `amdgpu/psp_14_0_2_ta.bin` from linux-firmware-20261124 (R3 §2.3),
  278,764 bytes, SHA-256 `21b8898e…c3b1bddd`. Its size is not a whole number of pages.
- **What the probe checks** (22 checks, 24 with the real file, after part 1's 27):
  - the real file's size and SHA-256, and that its memory is kernel read-only and not
    cloneable;
  - two made-up files, whose SHA-256 was worked out separately: one in each non-packaged
    folder, the same name in both (the user's comes first), a link to a file, a `.`
    component;
  - names: empty, `..` in every position, absolute: `B_BAD_VALUE`. Names that only
    contain `..` (`..x`, `x..`) are looked up;
  - an unterminated name, a name too long for the path, a missing file (plain and optional),
    an unknown flag;
  - a folder, a FIFO (answered at once), a link to `/dev/zero`, an empty file, a file one byte
    over 128 MiB;
  - a FIFO in the user's folder with a good file in the system's: the system's is loaded. A
    FIFO and an empty file: the first refusal;
  - wrong lengths and NULL; and no firmware left loaded at the end.
- **Not covered by the probe:**
  - the two packaged folders, which only a package fills; the system's has no `amdgpu/`
    files on the test machine;
  - a file exactly at the ceiling, which would put 128 MiB in kernel memory;
  - a file replaced between `stat` and `open` (`B_BUSY`), which needs a race;
  - "Disable user add-ons".
- **The run:** the module, the test driver and the probe at `ba6f37a4` (GCC 13.3), installed
  non-packaged on the RX 9060 XT machine at hrev60072+1826. The real file was put in the
  user's non-packaged firmware folder. Three runs, 10 s apart.
- **Result: 51 of 51 in each run,** part 1's 27 and the 24 firmware checks. Each run loaded
  the real file at 278,764 bytes with SHA-256 `21b8898e…c3b1bddd`, the same as `sha256sum` of
  the pinned file, in memory with protection `0x10` (`B_KERNEL_READ_AREA` only).
- **Syslog:**
  - each run logged every load (path, size, SHA-256) and every refusal;
  - the missing optional file logged nothing, the missing plain one "not found";
  - the same three handled `user_memcpy` faults per run as in part 1, from its bad-pointer
    checks, and 7 "client … freed" lines;
  - no panic. The driver and the module unloaded on removal; the module logged no clients or
    firmware left.
- **Seen by:** the agent, over ssh, in the probe's output and the syslog; the person at the
  machine watched the screen, and nothing on it changed during the runs.
- **Load:** the GPU was not touched. Each run wrote one 128 MiB file and deleted it; the
  runs took a few seconds each.
- **Afterwards** every file the test added was removed.

**Before each step on the test machine:** `uname -a`; the pkgman rollback state is noted;
every add-on is installed non-packaged (AGENTS.md §6). The person is told before anything that
could hang the machine: P2's register access, and P4's load.

## 11. Building, and the commit the test machine runs

- **The module uses private kernel structures:** a team's serial number, `vm_clone_area`,
  `vm_map_physical_memory`. So it must be built from the exact commit of the kernel it runs
  on.
- **Building one component on RenkuOS:** `configure --target-arch …` uses the installed
  compiler (`ReadMe.Compiling.md:145-149`), and `jam -q <target>` builds one add-on
  (`:217-235`). This is done on the build machine (`RENKU_BUILD_HOST`), in a dev tree, never
  in the reference clone.
- **Use the nightly's compiler, GCC 13.3 (tried 2026-12-04, at `ba6f37a4`):**
  - The +1826 nightly's `libroot.so` and `radeon_hd` say `GCC: … 13.3.0` in their `.comment`
    section. The kernel has no such section.
  - With `--target-arch x86_64` and the installed GCC 15.3 (from HaikuPorts), the kernel's
    `src/system/kernel/slab/Slab.cpp:366` fails: GCC 15 warns `-Wformat-overflow`, and the
    kernel is built with `-Werror` (`build/jam/ArchitectureRules:792`).
  - The Renku repository's `gcc-13.3.0_2023_08_10-6` package was unpacked into a private
    folder with `package extract`, not installed, so the build machine's own compiler stays
    as it is. Then `configure --cross-tools-prefix <folder>/x86_64-unknown-haiku-` was run,
    with links to that GCC and to the installed binutils (2.46.1).
  - `jam -q radeon_hd` then built cleanly. Its `.text`, `.rodata`, `.data` and `.bss` sizes
    equal the nightly's `radeon_hd`. The label differs: the nightly says `GCC: (GNU) 13.3.0`,
    this build `GCC: (2023_08_10) 13.3.0`.
  - The package's sha256 is recorded locally. It was fetched over HTTPS from the repository;
    the repository's own checksum for it was not read.
- **The nightly's commit is found from its version:**
  - nightly `hrev60072+N` is N commits after tag `hrev60072` (`2ffb9aef`) on `main`;
  - on 2026-12-04 the test machine ran `+1680`, which is `2b9cf5a1` (2026-12-01 23:05 UTC,
    matching its build date);
  - the newest nightly was `+1745`, `a99b785b` (2026-12-03 01:45 UTC).

  Found by counting (`git rev-list --count`) on the reference clone. It was not read from
  the package itself.
- **This note's pin, `ba6f37a4`, is `+1826`, and `main`'s head on 2026-12-04.** Between
  `+1745` and the pin, `main` gained changes that this design reads:
  - `fork()` no longer fails when an area goes away while it is copied (#695);
  - `exec()` from any thread (#691), which adds a field to `Team`;
  - devfs letting a new node replace an empty folder (#875).

  So M0 runs on a nightly at or after the pin. **Before the run,** the build commit is fixed
  to that nightly's, and every citation in this note to a file changed since `ba6f37a4` is
  read again there.
- **Moved to `c661e7e8`, hrev60072+2416 (2026-12-12),** the newest nightly (2026-12-10), before
  the test machine was updated to it. 880 files changed between the two; 31 of them are cited
  in the notes. `tools/cite-moves.py` mapped each citation of a changed file through
  `git diff`:
  - 195 citations had moved, with their lines unchanged. They were renumbered, and each
    one's text was compared, old lines against new: none differ.
  - 13 cited lines had changed. Each was read again: every claim still holds. The changes
    were the shared-area security fix (R9 §5.1), app_server's new area checks (R6),
    `CPUSet` becoming a `FixedSizeBitmap` (M1 §7), signals interrupting running threads
    as well as waiting ones (`signal.cpp:1411-1423`), FIFO opens undone on failure,
    `fill_thread_info` moved within `thread.cpp`, CR4 writes merged in `arch_cpu.cpp`, and
    comments.
  - Bare file names shared by several files were resolved by hand (`--means`); citations of
    other clones (idumych-radeon-gfx8, atomozero-powervr) keep those clones' pins.

  The clone's `fetch --depth 1` on the move marked `c661e7e8` shallow and hid its history;
  that line was taken out of `.git/shallow` (the commits were all present), and
  `tools/fetch-refs.sh --update` no longer fetches a commit the clone has.

## 12. Not verified

- **The module's three parts have run** on the RX 9060 XT machine (§10). The gate's real-VRAM
  case waits for a driver that maps a BAR (M1).
- **The non-shared device-mapping case of §6.2** was read in the source, not run. The test only
  checks the shared case, which is the one used.
- **The nightly-to-commit mapping** (§11) is by commit count and build date.
- **The size of NVIDIA's 620.85.02 GSP image** (§3.4): it is inside NVIDIA's installer, which
  was not unpacked.
- **Linux's file-type check** in `fs/kernel_read_file.c`: not in the checkout (§3.4).
- **The cost of hashing firmware at start-up** (§3.6).
- **Whether `B_FULL_LOCK` kernel areas' pages stay locked** after the source area is deleted
  while a clone exists. `vm_clone_area` notes that it doesn't ensure locking for clones
  (`vm.cpp:2972-2973`). The pages stay allocated (§6.1); whether they could be paged out then
  doesn't matter to the GPU, which no longer uses them.
- **What a legacy driver that publishes no devices does after probing** (P2): unloaded, by
  reading; not checked.

## Licences of the sources drawn on

- **RenkuOS/Source:** MIT for the files cited. `vm.cpp` and `VMDeviceCache.cpp` carry the
  NewOS licence too (their headers). `SHA256.cpp` is MIT (`:1-4`).
- **radeon_hd's render node:** MIT (`render_node.cpp:1-4`).
- **Linux:**
  - `drivers/base/firmware_loader/main.c` and `arch/x86/kernel/fpu/core.c`: GPL-2.0
    (`:1`), as is `include/linux/fs.h`;
  - `include/discovery.h`, `amdgpu_discovery.c` and `amdgpu_device.c`: AMD's MIT notice.

  Nothing is copied from the GPL files: the name check and the MXCSR reset are written fresh
  from their behaviour.
- **OpenBSD `firmload.c`:** ISC (`:3-17`).
- **NVIDIA's open kernel modules:** MIT.
- **New code:** MIT, under RenkuOS's D3 (R4 §10).
