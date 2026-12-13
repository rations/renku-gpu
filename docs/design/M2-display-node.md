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
| open | a layer file on the DRM primary minor, then `fops->open` (`drm_open`); records the opening team |
| control | `B_GET_ACCELERANT_SIGNATURE`: the accelerant's name, at most `length` bytes, with `user_strlcpy`. The node's own ops (§3.3). Any other op: `fops->unlocked_ioctl(file, op, buffer)` |
| read | `fops->read` (`drm_read`): vblank and flip events |
| select, deselect | `fops->poll`, with a wait entry whose wake calls `notify_select_event` |
| close | `fops->flush` (`amdgpu_flush`) |
| free | the cookie's mappings deleted, then the file's last `fput`: `fops->release` |

Every hook but `free` first checks that the caller's team is the one that opened the
descriptor; another team gets `B_NOT_ALLOWED` (R9 S5). A forked child holding the descriptor
can only close it.

### 3.2 Who is master

The first opener: app_server, whose open of `/dev/graphics` loads the driver (M1 §4.5).
Another program could open the node in the moment between publishing and app_server's open.
R9 S2 accepts that for now and records it. `capable()` is false for every program (S1), so
no one else can take master later.

### 3.3 Mapping a buffer

`RENKU_DRM_MAP {offset, size} -> address` and `RENKU_DRM_UNMAP {address}`, ops of the node
(above `B_DEVICE_OP_CODES_END`, outside DRM's `'d'` range), argument copied in and out
exactly with the gpu module.

1. A layer `vm_area_struct` for `[offset, offset + size)` in pages, shared and writable, is
   passed to `fops->mmap` (`drm_gem_mmap`): DRM looks up the offset, checks the file may map
   it, takes a reference on the object, and amdgpu sets its fault handler. Every refusal
   there is returned to the program.
2. A first fault on each page moves the buffer where the CPU can reach it (amdgpu's own
   handler).
3. The buffer is reserved, **pinned** (`ttm_bo_pin`) and checked to be still CPU-visible,
   then unreserved. Pinned, it can't move while mapped.
4. The fault handler is run again for every page; the layer's `vmf_insert_pfn_prot` records
   each page's physical address and caching instead of writing page tables.
5. The pages are mapped into the caller's team with `vm_map_physical_memory_vecs`:
   `B_KERNEL_AREA` (the team can't clone, delete, reprotect or resize it: `vm.cpp:2517`,
   `:2545`, `:2850`, `:3200`, `:4706`, `:6133`), `B_SHARED_AREA` (a fork gives the child a copy that faults),
   write-combined for VRAM. Never `B_CLONEABLE_AREA`.

The mapping is unmapped, unpinned and its reference dropped at `RENKU_DRM_UNMAP`, at the
descriptor's free, and when its team dies (the layer's team listener). The area goes first,
then the pin, then the reference, so no page is mapped after its buffer can move or be
freed.

**`unmap_mapping_range`** (M1 §3.14's correction): a mapped buffer is pinned and referenced,
so TTM can't move or free it, and the call should never find one of these mappings. If it
does, the mapping is deleted at once and a warning logged: the program then faults, which
is safe; a mapping onto memory that changed owner is not.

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

## 4. Threats and answers (R9 §6.3)

| R9 | Here |
|---|---|
| T1 | `drm_ioctl`'s copies unchanged, over the layer's checked `copy_*_user`; the node's own ops copied exactly with the gpu module |
| T4 | No register BAR mapped: §3.3 maps only buffer pages DRM's offset lookup gives, after the file check |
| T5 | amdgpu clears a dumb buffer at creation only while SDMA's buffer functions are on (`amdgpu_gem.c:1308-1314`, `amdgpu_object.c:721-735`); otherwise the buffer keeps what VRAM held. So the node refuses `DRM_IOCTL_MODE_CREATE_DUMB` while `adev->mman.buffer_funcs_enabled` is false: no uncleared VRAM reaches a program. Other buffer creation (M3) gets its own answer |
| T6 | Mapping only through `drm_vma_node_is_allowed`; no flink is used by the accelerant, and GEM flink stays Linux's (`DRM_AUTH`) |
| T7 | §3.3: pinned and referenced while mapped; `B_SHARED_AREA` against fork; areas deleted before unpin |
| T8 | First opener is master (S2); `GETFB` handles only for master (Linux's check kept) |
| T11 | The free hook deletes the mappings and runs `drm_release`, which frees the client's objects; a team's death closes its descriptors |
| T12 | DRM's EDID and DisplayPort checks unchanged |
| T14 | Every refusal in `drm_gem_mmap`, amdgpu's mmap and fault handlers is returned |
| T15 | R9 §9: frames measured, depth not; the machine session may use a `DEBUG_KERNEL_STACKS` kernel |
| S5 | Each hook checks the caller's team |

## 5. Tests (host, R9 C11, lighter)

- an ioctl with a bad pointer (NULL, a kernel address) and with a size beyond the buffer:
  `-EFAULT`, nothing written;
- a descriptor used from another team: refused; its free still cleans up;
- a mapping of an offset the file holds no handle for: refused;
- a team's death or the descriptor's free: every mapping deleted, every pin dropped;
- `CREATE_DUMB` while the buffer functions are off: refused;
- **planted:** the team check removed, the file check bypassed, the unpin before the area
  deletion, the dumb-buffer refusal removed; each must be caught.

## 6. Not verified

- That RenkuOS deletes a dying team's areas before its descriptors' free hooks run, or the
  other way round. The order of §3.3's teardown must hold either way.
- That the `B_SHARED_AREA` fork copy faults (read, not run).
- That `vm_map_physical_memory_vecs` gives write-combining for a whole VRAM range.
