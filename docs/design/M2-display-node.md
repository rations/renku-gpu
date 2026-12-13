# M2. The display node: design and threats

Plan phase 3, item 1: the node app_server's accelerant opens to drive the screen through
amdgpu's DRM interface. This note comes before the node's code (AGENTS.md §9, R9 C15). The
accelerant, libdrm and the console are later sections of M2.

Sources: `linux-7.3` and `renkuos-source` at their pins (SOURCES.md). Line numbers are theirs.

## 1. What Linux does, and what the node keeps

- **amdgpu's file operations** (`drivers/gpu/drm/amd/amdgpu/amdgpu_drv.c:3060-3076`): open is
  `drm_open`, flush `amdgpu_flush`, release `amdgpu_drm_release`, ioctl `amdgpu_drm_ioctl`
  (`drm_ioctl` inside), mmap `drm_gem_mmap`, poll `drm_poll`, read `drm_read`. The node calls
  these, through the device's `driver->fops`, on a Linux `struct file` of the layer's
  (`layer/src/linux/vfs.c`). Nothing in them is changed.
- **The first opener of the primary node is master** (`drm_file.c:340`,
  `drm_auth.c:317-334`). Mode setting needs master (`DRM_MASTER`, `drm_ioctl.c:611-632`).
- **An ioctl's argument is copied by `drm_ioctl`:** sizes from the command number and the
  kernel's own table, the index clamped with `array_index_nospec`, the rest zero-filled
  (`drm_ioctl.c:845-915`). Its `copy_from_user` and `copy_to_user` are the layer's:
  `IS_USER_ADDRESS`, then `user_memcpy`, failing with `-EFAULT` (R9 T1).
- **A mapping is checked against the open file** (`drm_gem.c:1307`,
  `drm_vma_node_is_allowed`): a program maps only buffers it holds a handle to (R9 T6).
  amdgpu refuses user-pointer buffers and `NO_CPU_ACCESS` ones (`amdgpu_gem.c:371-379`), and
  its fault handler moves a buffer into CPU-visible VRAM first, refusing a pinned one that
  isn't (`amdgpu_gem.c:119-150`, `amdgpu_object.c:1362-1398`).

## 2. RenkuOS's side

- **The hooks** (`headers/os/drivers/Drivers.h`, `device_hooks`): open, close, free,
  control, read, write, select, deselect. `close` runs when the descriptor is closed, `free`
  when no call of it runs any more.
- **ioctl** is `_kern_ioctl(fd, op, buffer, length)` (`libroot/posix/unistd/ioctl.c:19`,
  `:37`); a three-argument C call passes length 0 (`headers/posix/unistd.h:380-386`). So the
  node takes no size from `length`: `drm_ioctl` takes it from the command, as on Linux.
  devfs handles only disk ops itself (`devfs.cpp:1520-1600`), and the VFS only `FIONBIO`
  (`fs/fd.cpp:534-536`), so every DRM command reaches the node.
- **No mmap.** A mapping is made by an ioctl of the node's own (§3.3).
- **fork() copies every area** of the team, `B_KERNEL_AREA` ones included; a `B_SHARED_AREA`
  copy of a device mapping faults in the child (R9 §9, read 2026-12-13).

## 3. The design

### 3.1 The node

`/dev/graphics/amdgpu_<bus><device><function>` (M0's convention, `M0-shared-core.md:299`),
published by the driver (M1 §4.5) once amdgpu is bound.

| Hook | Does |
|---|---|
| open | a gpu module client (bound to the opening team); a layer file on the DRM primary minor, opened as Linux's `do_dentry_open` opens one (`fs/open.c:985-1035`): `chrdev_open`, then `drm_stub_open`, then `drm_open` |
| control | `B_GET_ACCELERANT_SIGNATURE`: the accelerant's name, the whole buffer checked with `IS_USER_ADDRESS`, then `user_strlcpy`. The node's own ops (§3.3). An op of type `'d'`: turned into Linux's encoding (§3.5), then `fops->unlocked_ioctl(file, op, buffer)`. Any other: `B_DEV_INVALID_IOCTL` (`drm_ioctl` looks only at the number, `drm_ioctl.c:841-864`, so no other op may reach it) |
| read | `fops->read` (`drm_read`): vblank and flip events |
| select, deselect | `B_SELECT_READ` only (any other is left unselected, `fs/fd.cpp:635-641`). `fops->poll` with a wait entry on the file's queue; a wake-up, which comes in the vblank interrupt, queues a work item, which polls again and, if readable, notifies the select pool in process context |
| close | every mapping (§3.3), then `fops->flush` (`amdgpu_flush`), then the client takes no more calls |
| free | mappings made by calls still running at close, the wait entry, then the file's last `fput`: `drm_release` |

Every hook but close, free and deselect first checks that the caller is the team that opened
the descriptor: the gpu module's `client_check`, by team id and serial number, so a later
team with a reused id fails too (M0's `gpu.cpp`, `client_check`). Another team gets `B_NOT_ALLOWED`
(R9 S5). A forked child holding the descriptor can only close it.

Code: `driver/node.cpp` (RenkuOS side), `layer/src/linux/drmnode.c` (Linux side),
`driver/node_amdgpu.c` (amdgpu's part of a mapping).

### 3.2 Who is master

The first opener: app_server, whose open of `/dev/graphics` loads the driver (M1 §4.5).
Another program could open the node in the moment between publishing and app_server's open.
R9 S2 accepts that for now and records it. `capable()` is false for every program (S1), so
no one else can take master later.

### 3.3 Mapping a buffer

`GPU_DRM_MAP {offset, size} -> address` and `GPU_DRM_UNMAP {address}`, ops of the node
(`GPU_COMMON_OP_BASE + 0x100` and `+ 0x101`, outside DRM's `'d'` type, in RenkuOS's `graphics/gpu/gpu_drm.h` since 2026-12-13, §7), each
argument copied in and out whole with the gpu module.

**Only the DRM master maps.** A mapped buffer is pinned (below), and a pinned buffer can't be
evicted, so another opener could otherwise hold all of the visible VRAM. Linux pins nothing
at mmap, so it needs no such rule.

1. A layer `vm_area_struct` for `[offset, offset + size)` in pages, shared and writable, is
   passed to `fops->mmap` (`drm_gem_mmap`): DRM looks up the offset, checks the file may map
   it, takes a reference on the object, and amdgpu sets its fault handler. Every refusal
   there is returned to the program. At most 1 GiB.
2. amdgpu's part (`node_amdgpu.c`) checks that the vma is one amdgpu's mmap made (TTM's
   `vm_ops`), that the caller is master, and that the buffer is a VRAM buffer the CPU may
   access: doorbell and MMIO_REMAP buffers are refused, as their pages are register BARs
   (`amdgpu_ttm.c:699-702`). It pins with `amdgpu_bo_pin(bo, VRAM)`, which keeps amdgpu's
   count of pinned memory (`amdgpu_object.c:934-1004`; a bare `ttm_bo_pin` interleaved with
   the display's pins would leave it wrong) and places a buffer not yet pinned in
   CPU-visible VRAM (`:972-974`).
3. The fault handler runs for every page, without retry; the layer's `vmf_insert_pfn_prot`
   records each page's frame and memory type instead of writing page tables. A wait cut
   short by a signal records nothing and fails the call with `EINTR`.
4. The pages must be **one contiguous run, write-combined, inside the CPU-visible VRAM
   aperture** (`amdgpu_ttm_io_mem_pfn`, `:704`). RenkuOS can't map scattered pages with a
   memory type: `vm_map_physical_memory_vecs` refuses one (`vm.cpp:2101-2102`) and maps
   with the area's default. Dumb buffers are contiguous (`AMDGPU_GEM_CREATE_VRAM_CONTIGUOUS`,
   `amdgpu_gem.c:1302-1304`). RAM pages and scattered buffers wait for M3.
5. The gpu module's `map_physical` maps the run into the caller's team
   (`gpu.cpp`, `map_physical`): `B_KERNEL_AREA` (the team can't clone, delete, reprotect or
   resize it: `vm.cpp:2517`, `:2545`, `:2850`, `:3200`, `:4706`, `:6133`), `B_SHARED_AREA`
   (a fork gives the child a copy that faults), at a random address, write-combined. Never
   `B_CLONEABLE_AREA`. Write-combined is the type amdgpu maps the aperture with itself
   (`ioremap_wc`, `amdgpu_ttm.c:2164`); x86 accepts an overlapping range of the same type
   (`arch_vm.cpp:570-573`) and, with `KDEBUG`, panics on a conflicting one (`:592`).

The mapping ends at `GPU_DRM_UNMAP`, at close and at free: the area first (the gpu
module's `unmap`), then the pin, then the reference (the vma's close), so no page is mapped
after its buffer can move or be freed.

**When RenkuOS deletes the areas itself** (read 2026-12-13):
- *Team death.* `team_delete_team` sends `TEAM_REMOVED` once the team has no threads
  (`team.cpp:3410`, `:3456`), then `RemoveAndPut` deletes every area of the team, kernel
  areas included (`:3468`; `VMAddressSpace.cpp:153-161`; `vm_delete_areas`,
  `vm.cpp:3515-3541`, has no filter). The descriptors are closed later still, when the
  `Team` object goes (`vfs_put_io_context`, `team.cpp:526`), and the node then unpins.
- *exec.* `vm_delete_areas` deletes every area (`team.cpp:2044`) while the descriptor stays
  open, then `TEAM_EXEC` is sent (`:2092`), before the new image runs.

The gpu module deletes a mapping's area only if the team still has it, by id, team, address
and size (`gpu.cpp`, `mapping_is_in_team`, `delete_mapping`; `vm_delete_area` acts only on
an area of the named team, `VMAddressSpaceLocking.cpp:273-291`). At its limit it forgets
mappings whose area is gone (`check_limits`), so before each map the node drops its own
records of those first, with their pins. After an exec, a buffer stays pinned until the
next map or the descriptor's close; the client's limit (256 mappings) bounds that.

**`unmap_mapping_range`** (M1 §3.14's correction): a mapped buffer is pinned and referenced,
so TTM can't move or free it, and its memory can't change owner while the area exists. A
call over a mapped range is logged with a warning and the area stays: it means a path this
note doesn't expect (amdgpu's reset and unplug, `amdgpu_device.c:4247`, `:5788`, are the
known callers; the node holds the driver loaded, so unplug can't come while it is open).

**Linux differs:** its mapping follows the buffer (refaulted after a move) and survives the
descriptor's close. Here a mapped buffer stays put, and closing the descriptor ends its
mappings. app_server maps only a few framebuffers (pinned anyway while shown). Many
mappings, as Vulkan makes, need the fault-driven design: M3.

### 3.4 What stays closed

- **No file descriptors from DRM** (PRIME, sync files, `DRM_IOCTL_MODE_CREATE_LEASE`): the
  layer's `get_unused_fd_flags` fails with `-EOPNOTSUPP` (M1 §3.18.4, step 3). Leases come
  with Decision 8b's descriptor passing.
- **No render node.** M3.
- **No debugfs.** Off in the build (R9 T16).

### 3.5 Two ioctl encodings (found on the card, plan phase 5)

A program on RenkuOS builds its request numbers with RenkuOS's `<sys/ioccom.h>`, which is
BSD's: `IOC_VOID` 0x20000000, `IOC_OUT` 0x40000000, `IOC_IN` 0x80000000, a 13-bit size
(`renkuos-source/headers/compatibility/bsd/sys/ioccom.h:34-55`, `:70-80`). libdrm's `drm.h`
includes it on every system but Linux (`libdrm-2.4.134/include/drm/drm.h:47`). Linux's
encoding has the two direction bits the other way round, `_IOC_WRITE` 1 and `_IOC_READ` 2
at bit 30, and a 14-bit size (`linux-7.3/include/uapi/asm-generic/ioctl.h:32`, `:44-66`).
`drm_ioctl` copies in and out by Linux's bits (`drm_ioctl.c:875-879`), so a write request in
RenkuOS's encoding reached amdgpu as zeros and a read request never copied back. The first
run on the card failed this way (`SET_CLIENT_CAP` answered `EINVAL`), and the host tests had
missed it because they built requests with Linux's macros.

So the node translates first: void, out, in and in-out become `_IOC_NONE`, `_IOC_READ`,
`_IOC_WRITE` and both, with the same type, number and size; any other pattern of the top
three bits is refused with `ENOTTY` before DRM sees it. Every DRM argument is far below
BSD's 8191-byte limit, so no size is lost. The host test now builds its requests the
RenkuOS way.

## 4. Threats and answers (R9 §6.3)

| R9 | Here |
|---|---|
| T1 | `drm_ioctl`'s copies unchanged, over the layer's checked `copy_*_user`; the node's own ops copied exactly with the gpu module |
| T4 | No register BAR mapped: §3.3 maps only a VRAM buffer's pages that DRM's offset lookup gives, after the file check; doorbell and MMIO_REMAP buffers are refused, and every page must lie in the CPU-visible VRAM aperture |
| T5 | amdgpu clears a dumb buffer at creation only while SDMA's buffer functions are on (`amdgpu_gem.c:1308-1314`, `amdgpu_object.c:721-735`); otherwise the buffer keeps what VRAM held. So amdgpu, with the port's patch 0003, refuses `DRM_IOCTL_MODE_CREATE_DUMB` while `adev->mman.buffer_funcs_enabled` is false: no uncleared VRAM reaches a program. Other buffer creation (M3) gets its own answer |
| T6 | Mapping only through `drm_vma_node_is_allowed`; no flink is used by the accelerant, and GEM flink stays Linux's (`DRM_AUTH`) |
| T7 | §3.3: pinned and referenced while mapped; `B_SHARED_AREA` against fork; areas deleted before unpin; only the master maps, so no other opener can pin VRAM |
| T8 | First opener is master (S2); `GETFB` handles only for master (Linux's check kept) |
| T11 | The free hook deletes the mappings and runs `drm_release`, which frees the client's objects; the team listener ends a dying or exec'ing team's mappings first (§3.3) |
| T12 | DRM's EDID and DisplayPort checks unchanged |
| T14 | Every refusal in `drm_gem_mmap`, amdgpu's mmap and fault handlers is returned |
| T15 | R9 §9: frames measured, depth not; the machine session may use a `DEBUG_KERNEL_STACKS` kernel |
| S5 | Each hook checks the caller's team |

## 5. Tests (host, R9 C11, lighter)

`tests/host/test_drmnode.c`, over a fake DRM file and fake driver ops (87 checks,
2026-12-13):
- a contiguous write-combined buffer maps, in the order mmap, pin, faults; its unmap
  releases the pin, then the reference, then the file;
- every refusal is returned and undone, with no buffer left: sizes of 0, not whole pages or
  over 1 GiB, an unaligned or wrapping offset, the file's mmap refusing, the pin refusing, a
  fault failing, a wait cut short, scattered pages, RAM pages, a range the driver refuses;
- a command not of type `'d'` never reaches the file's ioctl;
- `unmap_mapping_range` warns over a mapped buffer only.

**Planted, each caught** (`tests/host/mutations.tsv`): the driver's range refusal ignored,
scattered pages accepted, the reference dropped before the unpin, other commands passed to
`drm_ioctl`, RAM pages mapped, the pin kept after a failure.

**Not tested on the host:** the RenkuOS side (`driver/node.cpp`): the team check, the area
deleted before the unpin, the sweep after exec, select; and amdgpu's part
(`node_amdgpu.c`): the master check, the VRAM and aperture checks. They need RenkuOS and
the card, at the machine session (plan phase 5). `CREATE_DUMB` while the buffer functions
are off is refused inside amdgpu (patch 0003), also untested until then.

## 6. Not verified

- That the `B_SHARED_AREA` fork copy faults (read, not run).
- That `map_physical` of a VRAM range, write-combined, is accepted beside the layer's
  write-combined mapping of the aperture and the boot console's (read, `arch_vm.cpp:556-598`;
  not run).
- That amdgpu's dumb buffers come out contiguous and CPU-visible after `amdgpu_bo_pin` on
  this card (read, not run).

## 7. libdrm (plan phase 3, item 2)

A port of libdrm 2.4.134 (SOURCES.md), core and `libdrm_amdgpu`, in a dev tree of its own; a
RenkuOSPorts recipe comes later. It changes nothing in the kernel, so it has no threat note of
its own. Its one safety rule is below. Measured: `xf86drm.c` has 27 blocks per operating
system in 5,316 lines, `xf86drmMode.c` two; unchanged, the build stops at `major`, `minor`
and `makedev`, which RenkuOS doesn't have.

- **Nodes.** On Linux, libdrm finds nodes by device number and sysfs. On RenkuOS:
  - a node says what it is (`GPU_GET_DEVICE_INFO`, M0 §4). Only a node whose answer says
    `GPU_INTERFACE_DRM` is taken, and no other node is sent a DRM ioctl;
  - devfs gives a descriptor's path itself (`B_GET_PATH_FOR_DEVICE`,
    `renkuos-source/src/system/kernel/device_manager/devfs.cpp:1619-1629`);
  - `st_rdev` is devfs's id for the node (`devfs.cpp:1888-1889`), and stands in for the
    device number in `drmGetDeviceFromDevId`.
- **The safety rule: a display node is opened only when the caller names it** (driver name,
  bus id or `st_rdev`). Opening another driver's display node may start its hardware.
  - Listing devices (`drmGetDevices2`, `drmAvailable`) opens render nodes only. It finds a
    device's display node by its name with `stat`, using the naming rule now in RenkuOS's
    `graphics/gpu/gpu_drm.h`.
  - So a device with only a display node isn't listed. amdgpu has no render node until M3.
- **Minors don't exist.** `drmOpenMinor` treats a render "minor" as a render node's place in
  order; a primary minor gives `-ENODEV`. `drmOpen` by name or bus id walks the matching
  nodes in place of minors. It matches by name or bus position first, so it never opens
  another driver's display node.
- **Mapping.** `drm_mmap` and `drm_munmap` (`libdrm_macros.h`) become `drmRenkuOSMmap` and
  `drmRenkuOSMunmap`, exported for callers that would `mmap()` the DRM file on Linux:
  - they use the node's `GPU_DRM_MAP` and `GPU_DRM_UNMAP` (§3.3), whose numbers and
    structures moved from the driver to RenkuOS's `graphics/gpu/gpu_drm.h`;
  - only `MAP_SHARED` with `PROT_READ | PROT_WRITE` is accepted, without `MAP_FIXED`: the
    node maps read-write wherever it chooses, so anything else would give more than was
    asked;
  - `munmap()` takes no descriptor, so a list records which descriptor made each mapping. A
    record left behind when its descriptor closes is dropped when its address is given out
    again.
- **errno.** RenkuOS's `E*` values are negative, but libdrm and its callers test
  `ret < 0` on `-errno`. Also, RenkuOS's `ENOMEM` is `INT_MIN`, so `-ENOMEM` overflows: the
  unchanged build gave 25 warnings.
  - libdrm is built with `B_USE_POSITIVE_POSIX_ERRORS` (`headers/os/support/Errors.h:121-126`,
    `:195-200`), with `libposix_error_mapper` linked in. That library's hidden `_errnop`
    makes `errno` positive inside libdrm (`src/libs/posix_error_mapper/misc.cpp:21-29`).
  - So the returns are negative, as libdrm expects. **Callers that compare them with
    `-EINVAL` and the like, or read `errno` afterwards, must be built the same way**
    (`xf86drm.h`): the accelerant, and Mesa at M3. Mesa's recipe doesn't use the switch
    today (`renkuosports/sys-libs/mesa`, checked).
  - One difference: `-ENOMEM` comes back as `B_POSIX_ERROR_BASE`, not `B_NO_MEMORY`
    (`src/system/libroot/posix/errno.c:34-45`).
- **Tests run** (2026-12-13, the RenkuOS VM, hrev60072+2416, no GPU): the build of libdrm
  and `libdrm_amdgpu`, with no `-Woverflow` left. `renkuos/check-nodevice.c` in the dev tree,
  run once: 29 passed, 0 failed. It covers failure paths only: no node, `/dev/null` taken
  for nothing, the refused map arguments, and the sign of errors. Nothing has been run
  against a DRM node.


## 8. The KMS accelerant (plan phase 3, item 3)

`amdgpu_kms.accelerant`: the add-on app_server loads for the display node. It speaks KMS
through the libdrm of §7. It runs in app_server, the node's master (§3.2), and adds nothing
to the kernel, so no new threats. It is built as libdrm is (§7, errno), so libdrm's negative
returns are RenkuOS status codes it can hand back to app_server.

Sources: `renkuos-source/headers/os/add-ons/graphics/Accelerant.h` and
`src/servers/app/drawing/interface/local/AccelerantHWInterface.cpp` (cited as AHW).

- **How app_server uses it.**
  - It opens the node, asks `B_GET_ACCELERANT_SIGNATURE`, loads the add-on and calls
    `B_INIT_ACCELERANT` with the descriptor (AHW `:306-358`).
  - It requires six hooks: mode count, mode list, frame buffer config, set mode, get mode,
    pixel clock limits (AHW `:378-396`). Engine and clone hooks are "required" in the
    header, but app_server never fetches them; the game kit does.
  - It checks little in a mode (`HWInterface.cpp:1320-1328`), so the accelerant checks.
- **One head:** the first connected connector, a CRTC its encoder can drive, and that CRTC's
  primary plane. Atomic only (`DRM_CLIENT_CAP_UNIVERSAL_PLANES`, `DRM_CLIENT_CAP_ATOMIC`).
- **Modes.**
  - The connector's own modes, which come from EDID: 32-bit (`B_RGB32` is
    `DRM_FORMAT_XRGB8888`). Interlaced and double-scan modes are left out.
  - Plus **scaled modes** (plan phase 3). For each size in amdgpu's list
    (`amdgpu_dm_connector.c:2820-2836`) that is smaller than the native mode and that the
    monitor doesn't list (amdgpu's own rule, `:2852-2867`), a mode with the native timing
    and that size. This is how amdgpu builds such a mode for laptop panels (`:2796-2815`),
    and it keeps the refresh rate app_server shows true.
  - Setting a scaled mode gives the CRTC the native timing. The primary plane gets a buffer
    of the smaller size, whose source rectangle the display engine scales into a centred
    rectangle of the same shape (black bars when the shape differs). A test-only commit
    first lets amdgpu refuse a scale it can't do.
- **The monitor gets only timings it offered.** `SET_DISPLAY_MODE` accepts only a mode from
  the list. The timing must match exactly, the virtual width must equal the display width,
  and the virtual height must be the display height, or up to twice it plus one row for
  page flipping (AHW `:594-600`). Anything else is `B_BAD_VALUE`. `PROPOSE_DISPLAY_MODE`
  and the pixel clock limits answer from the list too.
  - app_server keeps the chosen mode per workspace and sets it again at boot (plan phase 3,
    `Workspace.cpp:51-67`), so a scaled mode survives a reboot if it is listed again.
- **Setting a mode** is one atomic commit with `ALLOW_MODESET`:
  - the connector's `CRTC_ID`;
  - the CRTC's `MODE_ID` (a mode blob) and `ACTIVE`;
  - the plane's `FB_ID`, `CRTC_ID` and source and destination rectangles.

  The frame buffer is a dumb buffer. Its size is page-aligned (`amdgpu_gem.c:1320-1321`),
  as the node's map needs (§3.3). It is cleared, added as an `XRGB8888` framebuffer, and
  mapped with `drmRenkuOSMmap`. The old buffer is freed only after the new mode is on
  screen. `frame_buffer_dma` is left NULL: no RenkuOS code reads it.
- **Page flipping:** `MOVE_DISPLAY` is a commit of the plane's source rectangle at the
  other page. It is blocking: the commit returns only after the flip
  (`drm_atomic_helper.c:2316-2319`; amdgpu waits unless the flip is async,
  `amdgpu_dm.c:5245-5247`, `:5309-5310`). After the hook returns, app_server writes into
  the page shown until then (AHW `:1544-1562`).
- **DPMS:** on and off, as the CRTC's `ACTIVE`.
- **EDID:** the connector's `EDID` blob, decoded with RenkuOS's accelerant helper
  (`src/add-ons/accelerants/common/decode_edid.c`, MIT, built in).
- **Retrace semaphore:** made on first request (app_server asks only when a program does,
  AHW `:1105-1120`). A thread waits on `drmWaitVBlank` for the head's CRTC and wakes the
  waiters, as intel_extreme's interrupt handler does (`intel_extreme.cpp:76-80`).
- **Not supported:**
  - cloning: `CLONE_ACCELERANT` fails, since another team's open isn't master and can't
    map (§3.3), so `BWindowScreen` gets no frame buffer;
  - a hardware cursor (app_server draws its own);
  - more than one head, and hotplug;
  - indexed colour, gamma, and amdgpu's "scaling mode" property.
- **Where it lives:** in the driver's dev tree for now, built on the VM against the libdrm
  build. Its home for the pull requests is open: RenkuOS/Source would need libdrm as a
  build package, and RenkuOSPorts has no accelerants.
- **The console** (plan item 4): app_server tells the kernel console where the frame buffer
  is (AHW `:665-675`). The kernel refuses any user address (`_user_frame_buffer_update`,
  `src/system/kernel/debug/frame_buffer_console.cpp:564-574`), and the map is in
  app_server's team. So the node must give the console a kernel mapping itself. That is
  item 4.

## 9. The console follows the screen (plan phase 3, item 4)

The kernel console (the on-screen debugger, and boot output) draws wherever
`frame_buffer_update` last pointed it. A zero address sends it back to the boot framebuffer
(`src/system/kernel/debug/frame_buffer_console.cpp:433-437`). vesa calls it after each mode
set (`src/add-ons/kernel/drivers/graphics/vesa/vesa.cpp:327`, `:351`) and with zero when
it is closed (`:481`). The accelerant can't do it (§8), so the node does:

- **When:**
  - after a DRM request that succeeded and can change what a CRTC shows: `ATOMIC`,
    `SETCRTC`, `PAGE_FLIP`, `SETPLANE`, `RMFB`, `CLOSEFB`. The node tells them apart as
    `drm_ioctl` does, by type and then number alone (`drm_ioctl.c:841`, `:853`,
    `:868-871`);
  - after a client is released, since releasing the master removes its framebuffers.
- **What:**
  - With every modeset lock held (`DRM_MODESET_LOCK_ALL_BEGIN`, `drm_modeset_lock.h:175`),
    the node takes the first active CRTC whose primary plane shows a framebuffer.
  - It gives the console that buffer's address inside amdgpu's own write-combined mapping of
    the visible VRAM (`aper_base_kaddr`, `amdgpu_ttm.c:2164-2165`). The address is computed
    as amdgpu computes a VRAM buffer's kernel address (`:662-666`), plus the plane's
    source offset. Width, height and pitch come from the plane.
- **Only if that address is right.** Otherwise the console goes back to the boot
  framebuffer. The buffer must be:
  - in VRAM, pinned (`ttm_bo.h:125`), and contiguous (amdgpu's own condition, `:664-665`);
  - linear, and `XRGB8888` or `ARGB8888`;
  - such that the shown rectangle lies wholly inside both the buffer and the visible VRAM.

  The accelerant's dumb buffers meet this (they are pinned for scanout); the check is for
  everything else. The values come from DRM's own state, not from the program, and the
  arithmetic is in 64 bits.
- **Order:** the bind lock (`pci.c:200-212`) is taken before the modeset locks, as when
  binding and unbinding. A node mutex keeps the console on the last state read.
  `frame_buffer_update` is called outside the layer, and only when the result changed.

**Threats (R9 §6.3).** No value from the program reaches the console. A program can do
only one thing: make the node read DRM's state again, after a request it was allowed to
make. Calling the console after a failed request is not possible, because the call comes
after success only.

**The rest risk, flagged:**
- Between a buffer's release and the node's next read, the console can hold an address in
  VRAM that a new buffer then uses. The aperture mapping stays for the device's life, so
  this is never a stray kernel memory write. At worst the debugger draws into another
  buffer's pixels.
- After the release, the boot framebuffer the console goes back to is not on screen
  either: amdgpu's display engine no longer scans it. Neither case is tested; both matter
  only while the debugger draws.
