# M11. Buffer sharing by descriptor (PRIME): design and threats

Plan: games under Wine (ARCHITECTURE §10.2, M11). A program turns a GPU buffer into a
descriptor (a dma-buf) and back into a handle, in the same program or in another one it
passed the descriptor to, as Linux's PRIME does. This note comes before the code (AGENTS.md
§9, R9 C15). It opens what M4 §3.5 kept closed "until its own note", and it is the kernel half
of Decision 8b (ARCHITECTURE §12, M8 §3).

Sources: `linux-7.3`, `mesa-26.3.1`, `libdrm-2.4.134`, `vkd3d-proton-3.2`, and
`renkuos-source` at `c661e7e8` (SOURCES.md). Line numbers are theirs. The gpu module is
cited in its RenkuOS dev tree (M4 §7), and the layer and the driver in the driver tree. Wine
is the RenkuOS port's dev tree, `wine-renku-dev` at `2168c358` (12.0-rc2 and 40 commits). It
is not pinned in SOURCES.md, because it is a dev tree, not a release.

## 0. In short

- **Why now:** a game (Unreal Engine 5.7, Direct3D 12 through vkd3d-proton 3.2 and Wine)
  exits at start with "Out of video memory" while most of the card is free. The chain is in
  §1.1. Its last link is the node refusing `PRIME_HANDLE_TO_FD` (`driver/node_commands.c:58-61`).
- **The code is Linux's, unchanged:** `drm_prime.c`, `amdgpu_dma_buf.c` and
  `drivers/dma-buf/dma-buf.c` are already compiled into the add-on. This step adds what they
  stand on in RenkuOS.
- **The descriptors are M4's:** a dma-buf becomes a descriptor of the gpu module's own kind,
  as sync files are (M4 §3.3). It can be passed with `SCM_RIGHTS` and inherited, and it works
  in whichever team holds it (S5, R9 §7).
- **New in the gpu module:** a seek hook. libdrm learns an imported buffer's size with
  `lseek` (§1.3), and RenkuOS gives `ESPIPE` to a descriptor without one (§2.2).
- **New in the layer:**
  - `fd_install` accepts dma-buf files as well as sync files;
  - `fget` finds them, so `dma_buf_get` can check them;
  - select learns the write event, which dma-buf's poll answers.
- **New in the node:** the two PRIME ioctls are forwarded, not refused.
- **The person's choices** (§3.6, 2026-12-20): imports from another device are allowed, and
  dma-buf's own ioctls are open, both as Linux has them.

## 1. What Linux does, and who needs it

### 1.1 The failing call, end to end

Seen on the card (2026-12-20, run 3, `WINEDEBUG=warn+vulkan`): `win32u_vkAllocateMemory
Failed to allocate memory, res -2`. That is `VK_ERROR_OUT_OF_DEVICE_MEMORY`, for a 2 MiB
dedicated allocation on RADV's memory type 0. The kernel logged nothing, and RADV did not
print its "Failed to allocate a buffer" line.

1. **vkd3d-proton asks for exportable memory.** It is a Windows build (`_WIN32`), so for a
   committed resource on a `D3D12_HEAP_FLAG_SHARED` heap it asks for a dedicated allocation
   with `VkExportMemoryAllocateInfo` `OPAQUE_WIN32` (`vkd3d-proton-3.2
   libs/vkd3d/resource.c:4373-4395`).
2. **Wine needs a descriptor for it.** Given export info, Wine allocates on the host, then
   asks for an `OPAQUE_FD` with `vkGetMemoryFdKHR` (`wine-renku-dev
   dlls/win32u/vulkan.c:1032-1045`). It fails the whole call on any error, returning
   `OUT_OF_HOST_MEMORY` and logging the real result (`:1070-1078`).
3. **RADV exports through the kernel.** It exports the buffer as a dma-buf descriptor
   (`radv_amdgpu_bo.c:1018-1030`), through libdrm's `drmPrimeHandleToFD` with
   `DRM_CLOEXEC | DRM_RDWR` (`libdrm amdgpu/amdgpu_bo.c:246-249`). If that fails, RADV
   returns `VK_ERROR_OUT_OF_DEVICE_MEMORY` and prints nothing (`radv_device.c:1900-1902`).
4. **The node refuses the export.** It answers `EOPNOTSUPP` (`driver/node_commands.c:58-61`,
   `driver/node.cpp:858-861`; M4 §3.5).

*Not seen directly:* that this allocation is the game's shared resource. The type, the
dedicated allocation and the silent `-2` match. A trace of the next run shows the refused
ioctl right before the failure (§4).

### 1.2 Export and import

- **Both ioctls are allowed on render nodes** (`drm_ioctl.c:680-681`, `DRM_RENDER_ALLOW`).
- **Export** (`drm_prime_handle_to_fd_ioctl`, `drm_prime.c:533-548`):
  - flags other than `DRM_CLOEXEC | DRM_RDWR` are refused (`:538-539`);
  - a descriptor number is reserved, the handle is looked up in the caller's own file only
    (`:440-442`), and the reserved number is installed last (`:510-531`).
  - **One dma-buf per buffer:** a buffer already exported gives the same dma-buf again
    (`:446-462`). A buffer whose handles are all gone can't be exported (`:382-383`).
- **amdgpu's export checks** (`amdgpu_dma_buf.c:415-437`):
  - a user-pointer buffer or a `VM_ALWAYS_VALID` buffer is refused with `-EPERM`
    (`:429-431`). So pages of one program's own memory (M8 G1) never reach another program.
  - `ttm_bo_setup_export` gives a system-memory buffer its pages (`ttm_bo.c:1543-1555`). It
    pins nothing.
- **Import** (`drm_gem_prime_fd_to_handle`, `drm_prime.c:292-360`):
  - `dma_buf_get` takes the descriptor and refuses anything that isn't a dma-buf: `-EBADF`
    for no file, `-EINVAL` for another kind (`dma-buf.c:834-854`).
  - A dma-buf imported before into the same file gives the same handle (`drm_prime.c:300-309`).
  - **From the same device,** amdgpu takes a reference on the very buffer, with no
    attachment (`amdgpu_dma_buf.c:593-602`). The display node and the render node are the
    primary and render minors of one DRM device (M2 §3, M3 §3.1), so app_server and a
    program share this way.
  - **From another device,** amdgpu attaches dynamically (`:605-618`). Its attach and pin
    hooks can pin the exporter's buffer in GTT (`:391-403`). See §3.6.
- **The end:** the dma-buf holds a reference to the buffer and to the DRM device. Its last
  put drops both (`drm_prime.c:266-275`).

### 1.3 What the programs do with the descriptor

- **libdrm's import** calls `drmPrimeFDToHandle`, then `lseek(fd, 0, SEEK_END)` for the size,
  then `lseek(fd, 0, SEEK_SET)`. It fails if the first seek fails (`amdgpu/amdgpu_bo.c:276-288`).
  RADV imports through it (`ac_linux_drm.c:923-948`).
- **dma-buf's seek** answers only `SEEK_END` and `SEEK_SET`, at offset 0, with the size or 0.
  Everything else is `-EINVAL` (`dma-buf.c:251-276`).
- **Wine** passes the descriptor to wineserver with `SCM_RIGHTS` (`dlls/ntdll/unix/server.c:946-974`,
  from `d3dkmt_object_create`, `dlls/win32u/d3dkmt.c:335-348`). wineserver keeps it as an
  anonymous fd and never seeks it, stats it or maps it (`server/d3dkmt.c:615-643`,
  `server/request.c:356-409`, `server/fd.c:2094-2108`).
- **dma-buf's other operations** (`dma-buf.c:609-617`):
  - `mmap`;
  - `poll`: readable once the writers' fences have signalled, writable once all of them have
    (`:349-365`);
  - ioctls (`:540-592`):
    - `DMA_BUF_IOCTL_SYNC`: amdgpu may move an unpinned buffer to GTT for a read
      (`amdgpu_dma_buf.c:332-359`);
    - `SET_NAME`;
    - `EXPORT_SYNC_FILE` and `IMPORT_SYNC_FILE`.

## 2. RenkuOS's side

### 2.1 What exists

- **The gpu module's descriptors** (M4 §3.3, §7): `file_reserve`, `file_install`, `file_get`,
  an owner detached before the driver unbinds the card. Hooks for ioctl, select, deselect,
  acquire and release (`gpu_module.h:95-108`). M4's probe passed these descriptors over Unix
  sockets, through fork and through a killed child.
- **The layer installs only sync files and syncobj files.** It tells them by their mount
  (the anonymous inodes') and their name (`layer/src/linux/vfs.c:586-598`). Its `fget` finds
  only those (`layer/src/linux/fd.c:17-24`).
- **dma-buf's file system** is mounted by the layer's `kern_mount` at the module's start
  (`dma-buf.c:1858`, `layer/src/linux/vfs.c:153-188`). Its type is named `"dmabuf"`
  (`dma-buf.c:222-226`), and each file is `alloc_file_pseudo(..., "dmabuf", ...)` on that
  mount (`:627-648`).
- **ioctl translation is generic:** any type, not only DRM's (`layer/src/linux/drmnode.c:272-295`).
  So dma-buf's ioctls (type `'b'`) arrive in Linux's encoding.
- **The layer's select asks for readable only** (`EPOLLIN`, `layer/src/linux/fd.c:108-117`).

### 2.2 What is missing

- **Seek.** The gpu module's `fd_ops` have no `fd_seek` (`gpu.cpp:1196-1212`), and RenkuOS
  then returns `ESPIPE` (`fd.cpp:977-980`). So libdrm's import would fail (§1.3).
- **Mapping a descriptor.** `mmap` takes a descriptor's vnode, and these descriptors have
  none, so it fails with `B_FILE_ERROR` (`vm.cpp:2348`, `vfs.cpp:4277-4285`). It fails
  closed, and stays so (§3.5).
- **Stat.** No `fd_read_stat` (`gpu.cpp:1210`). None of the readers in §1.3 stats a dma-buf.

## 3. The design

### 3.1 The node

- `PRIME_HANDLE_TO_FD` and `PRIME_FD_TO_HANDLE` become plain commands, forwarded to
  `drm_ioctl` like the others (`driver/node_commands.c`). Linux's flag check and handle
  lookup stay as they are.
- They are on the render node and on the display node, as Linux's flags allow (§1.2).
- **No new count** (M4 §3.6):
  - an import into one file gives one handle per dma-buf (`drm_prime.c:300-309`), so
    importing again adds nothing;
  - a buffer has at most one dma-buf (`:446-462`);
  - a team's descriptors are bounded by its table, 256 by default and at most 8192
    (`vfs.h:27-28`).

### 3.2 The layer

- **`renku_file_installable`** also accepts a file named `"dmabuf"` on the mount that
  `kern_mount` made for the type named `"dmabuf"`. The layer records that mount when it makes
  it. Every other file is still refused with a warning.
- **`fget` and `fdget`** find dma-buf descriptors too. `dma_buf_get` then checks the kind
  itself (`dma-buf.c:844-847`), as `drm_syncobj.c` and `sync_file.c` do for theirs.
- **Seek hook:** calls the file's `llseek` (`dma_buf_llseek`). A file without one answers
  `ESPIPE`, as RenkuOS does today, so sync files are unchanged.
- **Select:** the write event becomes `EPOLLOUT`, beside read as `EPOLLIN`, each passed on
  only when poll says so. Sync files and syncobj files never answer write, so they are
  unchanged.

### 3.3 The gpu module (RenkuOS/Source, `generic/gpu`, still `v1`)

- `gpu_file_hooks` gains `seek`, at the end: `off_t (*seek)(void* object, off_t pos, int
  seekType)`. A driver may leave it `NULL`, and then the descriptor answers `ESPIPE`.
- `sFileFDOps.fd_seek` calls it between `begin_call` and `end_call`, like the other hooks.
  So it fails once the owner has detached, and never runs driver code after `uninit_driver`.

### 3.4 Lifetimes

- A dma-buf descriptor keeps the buffer alive after its creator closes the node or dies, as
  on Linux. That is the point of sharing: the holder was given it explicitly.
- When the last descriptor and the last handle are gone, the buffer goes (`drm_prime.c:266-275`).
- **Driver unload:** the owner's detach releases every live dma-buf while the driver's code
  is loaded (M4 §3.3). Each release puts the buffer and the DRM device, before the card is
  unbound. A descriptor kept after that is dead: every operation fails, and freeing it calls
  nothing.
- **wineserver holds the game's dma-bufs.** They go when the game's handles to the shared
  resource close, which includes the game's death. Linux has the same arrangement.

### 3.5 What stays closed

- **`mmap` of a dma-buf descriptor:** RenkuOS fails it (§2.2), and it is not opened here.
  A program maps an imported buffer through its own node (M3), as RADV does. Then the
  mapping and its pin count against the mapping team's limits (`driver/node.cpp:518-544`).
- **Stat** (§2.2).
- **dma-buf heaps** (`/dev/dma_heap`), **udmabuf**, **DRM leases** (`file_clone_open`,
  `layer/src/linux/vfs.c:600-604`): not offered.

### 3.6 The person's choices

- **C1. Imports from another device. The person chose (2026-12-20): allowed, as Linux
  does.** (Recommended had been: refused for now.)
  - The case can't arise with one card. With two, amdgpu's dynamic attach can pin the
    exporter's buffer in GTT (§1.2), as Linux does.
  - **Accepted with it:** that pin is charged to no team (M3 §3.4), and the path is untested
    until a second card is. Linux bounds it the same way, by the buffers the exporter made.
  - No patch: amdgpu's import runs unchanged.
  - Not verified: whether the driver binds more than one card today.
- **C2. dma-buf's own ioctls. The person chose (2026-12-20): open as Linux has them**, as
  recommended.
  - `SYNC`, `SET_NAME`, `EXPORT_SYNC_FILE` and `IMPORT_SYNC_FILE`, with Linux's checks
    (`dma-buf.c:540-592`).
  - The sync files they make or take are M4's.
  - The cost: a holder can move an unpinned buffer to GTT with `SYNC` (§1.3), as on Linux.
    A buffer mapped through a node is pinned and doesn't move.

## 4. Threats and answers (R9 §6.3)

| Threat | Answer |
|---|---|
| A program reaches a buffer it wasn't given | A dma-buf is reached only through a descriptor. Descriptors pass only by explicit `SCM_RIGHTS` or inheritance (S5). There is no global name: GEM's `flink` and `GEM_OPEN` stay as Linux has them, authenticated clients only, so never on a render node (`drm_ioctl.c:673-674`). Handles belong to one file (§1.2). |
| A program exports another program's buffer | Export looks the handle up in the caller's own file only (`drm_prime.c:440-442`). |
| A program's own memory reaches another program | User-pointer and `VM_ALWAYS_VALID` buffers are refused at export (`amdgpu_dma_buf.c:429-431`). |
| Another kind of descriptor is passed to import (a socket, a sync file, a file) | `fget` gives `NULL` for anything that isn't the layer's, so `-EBADF`. A sync file gives `-EINVAL` from `dma_buf_get` (`dma-buf.c:841-847`). |
| Bad flags, bad handle | `-EINVAL` (`drm_prime.c:538-539`) and `-ENOENT` (`:440-442`), from Linux's code. |
| Kernel memory exhausted by exports or imports | One dma-buf per buffer, and one handle per dma-buf per file (§3.1). Descriptors are bounded by RenkuOS's table. A full table gives `-EMFILE` before anything is made, and a failed export gives the number back (`drm_prime.c:516-524`). |
| Pinned memory exhausted through imported buffers | Mapping an imported buffer pins it against the mapping team's limit (`driver/node.cpp:518-544`). Imports from another device can pin in GTT uncharged, as on Linux; accepted (C1), and only possible with two cards. |
| Driver code reached after unload | The owner's detach (M4 §3.3). The seek hook goes through `begin_call` like the others (§3.3). |
| A seek used as an oracle or to move a position | `dma_buf_llseek` keeps no position. It returns only the size or 0 (`dma-buf.c:251-276`). |
| A shim turning a failing check into success | None. The new paths call Linux's code, and its errors reach the program. |

## 5. Tests

**Host** (the layer's suite, for the safety rules only):
- `renku_file_installable`:
  - accepts a `"dmabuf"` file on dma-buf's mount;
  - refuses one of that name on another mount, and refuses other names on dma-buf's mount.
  - Planted: accepting by name alone, and by mount alone.
- The seek hook: `SEEK_END`/0 gives the size, `SEEK_SET`/0 gives 0, anything else `EINVAL`. A
  file without `llseek` gives `ESPIPE`. Planted: a missing offset check.
- Select: write passes on only when poll says `EPOLLOUT`. Planted: write as read.

**gpu module** (its test driver and probe): the seek hook, and seek on a detached owner
failing without a call. Planted: calling the hook without `begin_call`.

**Card** (a probe in the libdrm tree, `check-prime`; light load, seconds; the person's OK
first):
- Export a buffer, then import it into the same file: the same handle comes back.
- `lseek` gives its size.
- Pass the descriptor to a child over a socket pair. The child imports it on its own render
  node, maps it and writes a pattern, and the parent reads the pattern through its own
  mapping.
- Failure paths:
  - bad flags;
  - a bad handle;
  - a socket, a sync file and a closed number given to import;
  - export of a user-pointer buffer (`-EPERM`) and of a local buffer (`-EPERM`);
  - `mmap` of the descriptor (fails);
  - a full descriptor table (`-EMFILE`, nothing left over);
  - the parent exits first, and the child still reads;
  - the child is killed while holding the descriptor, and the buffer goes.
- After it passes: the game, with `strace -e ioctl` on its team for the first run, to see the
  export succeed where it was refused.

**Not tested:** imports from another device (C1), which need a second card.

## 6. Not verified

- That the game's failing allocation is its shared resource (§1.1). Shown by the trace in §5.
- That dma-buf's mount and files behave on the card as the anonymous inodes' do. The layer's
  `alloc_anon_inode` and `alloc_file_pseudo` serve both (`layer/src/linux/vfs.c:277-297`,
  `:385-416`), but no dma-buf file has been made on the card yet.
- Whether the driver binds more than one card (C1).
- What Wine does with shared resources after the export: keyed mutexes and D3DKMT syncs
  (`dlls/win32u/vulkan.c:1001-1008`). They use timeline semaphores and syncobj descriptors,
  which M4 gives. Seen when the game runs.

## 7. As built (2026-12-20)

**RenkuOS dev tree**, on the 2416 work branch:
- the gpu module's seek hook (`gpu_file_hooks.seek`, NULL meaning `ESPIPE`, called inside
  `begin_call`/`end_call`);
- its test driver and probe: seek through the hook, the `EINVAL` refusals, `ESPIPE` for an
  owner with no hook, and seek failing after the owner detaches.

**Driver tree:**
- the layer:
  - it records dma-buf's mount and lets its files be installed (§3.2);
  - `FMODE_LSEEK` is set and `vfs_llseek` added;
  - the seek hook goes through `files.cpp`;
  - select takes write, and wake-ups carry their events.
- the node: both PRIME commands are open (§3.1).

**libdrm tree:** `check-prime`, the probe in §5; `check-submit` no longer expects PRIME to be
refused.

**Found while building:** `dma_buf_poll` wakes its own waiter when the buffer is idle
(`dma-buf.c:357-370`). The old bridge polled again on every wake-up, so a select on an idle
dma-buf would have looped. Now each wake-up names its events (`EPOLLIN`/`EPOLLOUT`), and only an
unnamed one polls again. Planted bugs cover it.

**Run on the build machine:**
- the layer's host suite passes in full (`test_fd` 298 checks, `test_commands` 24);
- 20 planted-bug rows for `fd` and `vfs` are all caught;
- the RenkuOS VM builds the gpu module, its test driver and probe, the driver, the accelerant
  and both probes without errors.

**Not done:**
- The planted "missing offset check" in §5 does not apply. The offset rules are in dma-buf.c's
  own `llseek`, which is Linux's code unchanged; the host test checks them through a fake.
- The gpu module's planted "hook without `begin_call`" was not run. It would need a broken
  module on the card.
- `files.cpp` and `node.cpp` are RenkuOS-side and only built, not host-tested.

**On the card** (RX 9060 XT, 1002:7590, RenkuOS hrev60072+2416, 2026-12-20, one run each
unless said; the desktop came up through amdgpu after each install; light load, the GPU at
31-34 °C edge):
- The gpu module's probe passed 117 of 117, the seek-hook checks included.
- `check-prime`, run 1, failed every export with `EINVAL`, a missing handle included, and then
  hung waiting for a child.
  - The cause was the open flags. libdrm passes `DRM_CLOEXEC | DRM_RDWR`
    (`amdgpu_bo.c:246-249`), and those are `O_CLOEXEC | O_RDWR` (`drm.h:912-913`).
    `O_CLOEXEC` is 0x40 in RenkuOS (`headers/posix/fcntl.h:50`), but the driver is built
    with Linux's value, `1 << 19` (`asm-generic/fcntl.h:66`). So `drm_prime.c:538-539`
    refused the unknown bit before it looked up the handle.
  - The node now copies export's argument once, as it does for CTX, and translates the flags
    on that copy. It refuses any other bit with Linux's `EINVAL` rather than pass on a RenkuOS
    bit. Linux's handler then runs on the copy with the table's `DRM_RENDER_ALLOW`
    (`drm_ioctl.c:680`), and the program gets its own flags back.
  - `node.cpp` checks the RenkuOS values against RenkuOS's `fcntl.h`. Host tests cover it,
    with 4 planted bugs, all caught.
  - The probe also got a watchdog, so it can no longer hang.
- `check-prime`, run 2, passed 36 of 37. The full-table child failed in its own setup:
  RenkuOS refuses `RLIMIT_NOFILE` with a hard limit other than its largest
  (`vfs.cpp:5363-5366`). The probe now lowers only the soft limit.
- `check-prime`, run 3, passed 37 of 37: export, seek, the same handle on re-import,
  `poll`, the dma-buf ioctls, sync files, every refusal in §5, three child teams (after the
  creator exited, and after the holder was killed), `EMFILE` with a full table, and GTT usage
  back where it started.
- `check-submit` passed 43 of 43.
- Way of the Hunter 2, run 4: the failing allocation of §1.1 is gone. Wine no longer logs
  `res -2`.
  - The game's shared resources open in Wine. The two warnings after each open are the
    optional keyed-mutex and sync opens (`win32u/d3dkmt.c:1599-1601`).
  - The game made its 1920×1080 swapchain and ran for 167 s, then crashed with an access
    violation in its own code (reading `0x0000001d00000027`; no symbols; no minidump written).
    The screen was black with the cursor until then.
  - Every memory field in the crash report is 0, as in run 1, so they say nothing.
  - Not yet known: whether that crash comes from the GPU path.
- Not seen yet: the export call itself in a trace of the game (§6). The game was run without
  strace, so the trace would not slow it.

## Licences

`drm_prime.c` is MIT; `dma-buf.c` is GPL-2.0-only; `amdgpu_dma_buf.c` is MIT. All three are in
the add-on already. The layer's new code is MIT, and the gpu module's change is MIT, as
RenkuOS's.
