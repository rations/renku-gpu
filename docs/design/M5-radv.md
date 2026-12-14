# M5. RADV on amdgpu

Plan step D (ARCHITECTURE §10.2, M5): Mesa's Vulkan driver for AMD, RADV, runs on RenkuOS's
amdgpu through RenkuOS's libdrm, as it does on Linux. Gate: `vulkaninfo` lists the card with
`timelineSemaphore`, and an offscreen render matches lavapipe's.

Sources: `mesa-26.3.1`, `libdrm-2.4.134`, `linux-7.3`, `Vulkan-Tools-1.4.369`, `idumych-mesa-renku`, `renkuosports`
at `e4b0339`, and `renkuos-source` at `c661e7e8` (SOURCES.md). Line numbers are theirs.

**The person chose, 2026-12-14:** OpenGL on AMD is radeonsi on amdgpu, as on Linux (§5). The
Mesa base is their RenkuOSPorts recipe, 26.3.1.

## 0. In short

- **RADV uses Mesa's own Linux path,** `ac_linux_drm.c` over libdrm_amdgpu, unchanged. The
  kernel side is M2 to M4's.
- **Small Mesa changes and two in libdrm** (§2, §4.1). No kernel change, so no threat note
  of its own (§6).
- **The gate passed on the card, 2026-12-14** (§4.1): `vulkaninfo` lists the RX 9060 XT
  with `timelineSemaphore`, and RADV's render on the GPU matches lavapipe's. Three runs
  before that stopped, each on a RenkuOS difference that Linux hides; each is fixed.

## 1. The base

- **RenkuOSPorts' Mesa recipe** (`sys-libs/mesa/mesa-26.3.1.recipe`) is the person's: the
  EGL fixes, then `VK_RENKU_surface` (`f976447`).
  - Since 2026-12-05 it also has Ian Dumych's radeonsi on radeon_hd (`35e8938b6`,
    `ddcdb0f22`, PR #46).
  - On x86_64, `-Damdgpu-haiku=true` replaces `ac_linux_drm.c` and libdrm for the whole build,
    with a back end for the radeon_hd render node and libdrm declarations of its own
    (patchset `0009`–`0011`).
- **The dev branch** `renku-26.3.1-amdgpu` is that patchset, 11 patches, with three commits
  on top. It is built with `amdgpu-haiku` off.
- **How it joins Ian's path is asked of him** (forum, 2026-12-14). There are two ways:
  - both transports in one build, as Mesa carries virtio beside amdgpu (`ac_drm_device`'s
    `is_virtio`, `src/amd/common/ac_linux_drm.c:21-31`);
  - or amdgpu later also takes Stoney, as Linux's does
    (`drivers/gpu/drm/amd/amdgpu/amdgpu_drv.c:2023`), and the RenkuOS back end retires.

  No code for either until he answers.
- **26.3.1, not 26.3.2:** 26.3.2 is out, but the recipe is 26.3.1, and the work should stay
  mergeable into it.

## 2. What changes

**Mesa** (the dev branch):

1. **`meson: Use libdrm for amdgpu on RenkuOS.`**
   - Mesa looks for libdrm only on systems in `system_has_kms_drm` (`meson.build:160`,
     `:803-823`). Without it, `HAVE_LIBDRM` is unset, `util/libdrm.h` gives a no-op libdrm
     (`:26-33`), and `util_sync_provider_drm` returns NULL (`util/u_sync_provider.h:40-47`).
     RADV then refuses the device: "syncobj support is missing" (`ac_gpu_info.c:1514-1517`).
   - So on Haiku, libdrm is required when an amdgpu driver is built and `amdgpu-haiku` is not.
     `system_has_kms_drm` stays false, which leaves out the display WSI
     (`src/vulkan/wsi/meson.build:41`), KMS and GBM.
   - That compiles `u_sync_provider.c`, `vk_drm_syncobj.c` and `wsi_common_drm.c`
     (`src/util/meson.build:319-322`, `src/vulkan/runtime/meson.build:58-61`,
     `src/vulkan/wsi/meson.build:8-10`).
   - It also builds Mesa with `B_USE_POSITIVE_POSIX_ERRORS` and links `libposix_error_mapper`,
     as libdrm is built (M2 §7). RADV compares libdrm's returns with `-ENOMEM`,
     `-ECANCELED`, `-ENODATA` and `-ETIME` (`radv_amdgpu_cs.c:1869-1887`), and reads
     `errno == ETIME` (`vk_drm_syncobj.c:232`, `:356`).
2. **`radv: Don't offer VK_EXT_physical_device_drm on Haiku.`** RenkuOS has no `major()` or
   `minor()`, and a node's `st_rdev` is devfs's own id. RADV already leaves the extension
   out on Windows for the same reason (`radv_physical_device.c:899-901`, `:2479`).
3. **`util/os_drm: Include unistd.h for ioctl().`** RenkuOS declares `ioctl()` in
   `unistd.h` (`headers/posix/unistd.h:382`), not in `sys/ioctl.h`.

Found on the card (§4.1):

4. **`radv: Only finish RGP tracing when it was set up.`**
5. **`radv: Don't leave a failed shader arena's block on the free list.`** An upstream bug in
   a failure path.
6. **`radv/amdgpu: Map buffers through the node on RenkuOS.`** With RenkuOS's libdrm only;
   `VK_EXT_map_memory_placed` isn't offered on Haiku.

**libdrm:**
- `libsync.h` takes `_IOWR` from `sys/ioccom.h` on RenkuOS, as `drm.h` does. Its
  three-argument `ioctl()` is enough: the layer takes the size from the request number
  (`layer/src/linux/fd.c:171-181`, `drmnode.c:272-295`).
- Found on the card: `drm_mmap` and `drm_munmap` take any length and map whole pages, as
  `mmap()` does (§4.1).

**What needed nothing:**
- RADV finds devices through libdrm's `drmGetDevices2` (`vk_instance.c:413-442`), which lists
  render nodes (M2 §7).
- It reads the nodes with `stat` only (`radv_physical_device.c:2871-2890`).
- Everything else compiled: 769 of 772 files on the first try.

## 3. Tools for the gate

- **`vulkaninfo`:** RenkuOS has no package of it, and RenkuOSPorts has no Vulkan-Tools
  recipe. Vulkan-Tools 1.4.369, the version of RenkuOSPorts' Vulkan headers, builds unchanged
  on RenkuOS, with no window-system platform (`vulkaninfo/CMakeLists.txt`).
- **`probes/m5-render`:** an offscreen render compared with lavapipe's (its README). On the
  VM, lavapipe draws the expected 20,864 pixels, the same in two runs.

## 4. The test on the card

Nothing is installed in the system or as an add-on:
- the driver, the libdrm it was linked with, `vulkaninfo` and the probe go in one folder;
- the loader is pointed at RADV for one command at a time, with `VK_DRIVER_FILES`;
- other programs never see RADV.

The loader would also find a manifest in any add-ons folder, non-packaged ones included
(`media-libs/vulkan-loader/patches/vulkan_loader-1.4.369.patchset:164`), but that is for a
later step.

The run:
1. `vulkaninfo --summary`, and `m5_render list`: the card, with `timelineSemaphore`.
2. `m5_render render` once with RADV, then compared with lavapipe's picture from the same
   machine.

The load is one draw and one copy, under a second. A hang is reset by the queue reset tested
in M4.

### 4.1 On the card, 2026-12-14

On the RX 9060 XT (1002:7590), RenkuOS hrev60072+2416, with the M4 driver. Each command was
run once, over ssh. The outputs, the syslog and both crash reports are kept with the run's
captures.

**First run: a crash when the device closed.** `vulkaninfo` loaded RADV, opened the card and
created a device on it. It then stopped in `radv_destroy_device`, at libroot's check that a
mutex is set up (`mutex->owner == -1`).
- `radv_device_finish_rgp` always tears down the tracing state (`radv_device.c:584-589`), but
  `radv_device_init_rgp` sets it up only for RGP tracing (`:552`).
- Haiku has no futex in Mesa (`futex.h:28-40`), so `simple_mtx` is a once-flag plus a
  `mtx_t` (`simple_mtx.h:148-203`).
- RenkuOS's once-flag starts at -1 (`pthread.h:45`), and a zeroed one reads as "wait on
  semaphore 0" (`pthread_once.cpp:15-23`). So the mutex was never set up. On Linux, zero is a
  valid start for both, which hides the bug there.
- Fix: tear tracing down only when it was set up (Mesa commit "radv: Only finish RGP tracing
  when it was set up.").

**Second run: a crash at the first pipeline.**
- `vulkaninfo --summary` passed and exited 0: one device, "AMD Radeon Graphics (RADV
  GFX1200)", 1002:7590, Vulkan 1.4.363, Mesa 26.3.1.
- `m5_render list` showed lavapipe and RADV, both with `timelineSemaphore`.
- lavapipe's picture was rendered on the machine.
- The RADV render stopped in `radv_alloc_shader_memory`, under `vkCreateGraphicsPipelines`,
  before any work reached the GPU. In the crash report, the hole taken from the free list
  and the new block from the block pool are the same object.
  - `radv_create_shader_arena` puts the arena's first block on the free list, then maps the
    arena. When the map fails, it gives the block back to the pool and leaves it on the free
    list (`radv_shader.c:1199-1226`). That is an upstream bug: a failed map becomes a crash
    rather than an error.
  - The map failed because RADV maps with `mmap()` on the device descriptor
    (`winsys/amdgpu/radv_amdgpu_bo.c:747`), and a RenkuOS device has no `mmap()`. RenkuOS's
    libdrm maps through the node, at an address the node chooses (`drmRenkuOSMmap`, used by
    M3's gate).
  - Fixes: the block goes on the free list only once the arena is complete; RADV maps and
    unmaps through RenkuOS's libdrm (only when built with it, so the `amdgpu-haiku` build is
    unchanged); and `VK_EXT_map_memory_placed` isn't offered on Haiku, since a placed map
    can't be honoured.

After the second run the card was idle: edge 37 °C, junction 38 °C, memory 57 °C, 7.0 W,
fan 0 RPM. Both times the kernel freed the program's GPU client ("gpu: client of team …
freed").

**Third run: the first submission refused.** With both fixes, `vulkaninfo` and
`m5_render list` passed again, and the pipeline was built. `vkQueueSubmit` returned
`VK_ERROR_DEVICE_LOST`, with nothing in the syslog.
- RADV turns any failure while submitting into "device lost" (`radv_queue.c:1922-1932`),
  and reports the cause only to a debug-utils messenger (`vk_log.c:113-133`). So the probe
  now registers one, which prints the driver's warnings and errors. It showed
  `VK_ERROR_OUT_OF_DEVICE_MEMORY` from the queue's preamble (`radv_queue.c:1192`).
- RenkuOS's `strace` showed which call failed: the node's `GPU_DRM_MAP` refused two maps
  with `B_BAD_VALUE`. The node maps whole pages only (`gpu_drm.h`; the layer's
  `renku_drm_map` refuses other sizes), and RADV maps a buffer with the size it asked for,
  under a page for the preamble's descriptors.
- `mmap()` takes any length and maps whole pages (`linux-7.3` `mm/mmap.c:372`, `munmap()`
  at `mm/vma.c:1720`). So libdrm's `drm_mmap` and `drm_munmap` now round up the same way.
  amdgpu makes every buffer whole pages (`amdgpu_object.c:657-659`), and DRM refuses a range
  past its buffer (`drm_gem.c:1381-1382`), so nothing past the buffer is mapped. The
  kernel's check is unchanged.

**Fourth run: the gate passes.** RADV with the three Mesa fixes, and libdrm with the
rounding, once each:
- `m5_render render RADV`: the draw and the copy ran on the GPU, the timeline semaphore
  reached 1, and the picture was written.
- `m5_render compare` with lavapipe's picture from the same machine: 20,864 pixels drawn in
  each, 1,132 differing by 1 in a channel (the interpolated triangle), none by more: a match.
- The syslog after the run held only the programs' clients being freed: no amdgpu error, no
  ring timeout, no reset.
- The card after the run: edge 37 °C, junction 38 °C, memory 57 °C, 8.0 W, fan 0 RPM.

The agent compared the pictures over ssh and looked at the GPU's one; the run drew offscreen,
so nothing showed on the machine's screen.

Not run yet: anything beyond this one draw; RADV installed where other programs find it.

## 5. OpenGL on AMD: radeonsi

Linux uses radeonsi for every AMD card under amdgpu:
- Mesa's loader maps 0x1002 to radeonsi when the kernel driver is amdgpu
  (`src/loader/pci_id_driver_map.h:63`, `loader.c:127-136`);
- it uses Zink only for NVIDIA Turing and newer (`loader.c:149-190`).

So step F, for AMD, becomes radeonsi on amdgpu, presented as Ian's EGL code presents it for
radeon_hd. radeonsi needs libelf when compute is built (`meson.build:2154-2155`), which RADV
doesn't. Ian's patch avoids that with its own stand-in (`ac_rtld_nolibelf.c`). Which way is
right here is for step F.

## 6. Security

- **No kernel change.** RADV is a program like check-submit. It reaches the card only
  through the render node, and every check of M2 to M4 applies to it: sizes, pointers,
  handles, another team's objects, counts and the reset of a bad submission.
- **Error numbers:** `B_USE_POSITIVE_POSIX_ERRORS` changes how errors are spelled inside
  Mesa's own libraries, not what the kernel allows.

## 7. Not verified

- Whether upstream Mesa has already fixed the shader arena's failure path: only 26.3.1 was
  read.
- Host-pointer buffers (`VK_EXT_external_memory_host`): RADV makes them with amdgpu's
  `GEM_USERPTR`, which RenkuOS's amdgpu refuses (M3 §3.5). Whether RADV still offers the
  extension, and fails cleanly, is not checked.
- Whether all of Mesa can be built with positive POSIX errors in the RenkuOSPorts recipe,
  where lavapipe and the EGL driver share the build. In the dev build only RADV was built.
  Ian's back end turns RenkuOS's negative errors around itself
  (`idumych-mesa-renku/src/amd/common/haiku/ac_haiku_drm.c:42-52`), so his path and this switch don't mix as they are. That is part
  of the question to him.
- `amdgpu.ids`: libdrm looks for it under `/boot/system/non-packaged/data/libdrm/`, so the
  card's marketing name is unknown until a libdrm recipe installs it (M3 §8).
- RADV's video queues: the kernel starts no VCN or JPEG (M1 §1), so they should be absent.
  What RADV makes of that is seen on the card.
