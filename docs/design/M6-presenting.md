# M6. Presenting on the GPU

Plan step E (ARCHITECTURE §10.2, M6): RADV shows its frames in a window through
`VK_RENKU_surface`. Gate: a Vulkan window "draws correctly when resized, minimized and
restored, first with `RADV_DEBUG=nodma`, then without; the compositor waits on amdgpu's
vblank, and the tearing test shows none".

Sources: `mesa-26.3.1` and `linux-7.3` (SOURCES.md); line numbers are theirs. The RenkuOS
back end is the person's (RenkuOSPorts' Mesa recipe, `f976447`); in the Mesa dev branch it is
`a8f660a`, and lavapipe's surface gate is `f634f90`. The research is
[R6](../research/R6-presenting.md); this note does its §5 steps 1 to 4.

## 0. In short

- **Three small Mesa changes, all in userland** (§1). Two are in the RenkuOS back end, so every
  GPU driver gets them. The third gives RADV the surface, as lavapipe has it.
- **No kernel change** (§2). The kernel already gives RADV what presenting needs: an SDMA
  queue (M4), timeline sync objects (M5), and a refusal of PRIME that Mesa falls back from.
- **Passed on the VM with lavapipe, not run on the card yet** (§4).

## 1. What changes

Mesa dev branch `renku-26.3.1-amdgpu`, after M5's commits:

1. **`b557be3` The back end waits for the frame's copy before reading it** (R6 §2.2).
   - With a GPU driver the image reaches its host buffer through a copy on the GPU. The
     common present waits for that copy's fence only for a software driver
     (`src/vulkan/wsi/wsi_common.c:2889-2892`). The RenkuOS present then read the buffer at
     once, so with RADV it could show a frame the GPU was still writing.
   - The present now waits on `chain->base.fences[image_index]` first, as X11 does
     (`wsi_common_x11.c:2555-2559`). For lavapipe the fence has already signalled.
   - A failed wait (a lost device) gives the image back and returns the error. No frame is
     shown from an unfinished copy.
2. **`82616fd` A GPU driver's frames go into memory the CPU reads quickly** (R6 §2.3).
   - The present reads every pixel with the CPU. The common choice for a GPU driver is the
     first host-coherent type (`wsi_common.c:3081-3090`). On RADV that is write-combined GTT
     (`src/amd/vulkan/radv_physical_device.c:531-537`).
   - The back end now picks:
     1. a cached type that is not device-local (RADV's `:557-565`);
     2. else any host-coherent type that is not device-local;
     3. else, where every host-coherent type is device-local, the common selection, cached
        first. lavapipe is such a case, so it keeps the memory it had.
   - *Design choice:* the search is in the back end, not in the common
     `wsi_configure_cpu_image`, so no other platform changes. It falls back by itself, because
     the common search's deny path ends in `UNREACHABLE` when nothing fits (`:3069`).
   - **On this kernel it changes no speed yet.** amdgpu drops write-combining from GTT when
     the kernel has no PAT (`linux-7.3/drivers/gpu/drm/amd/amdgpu/amdgpu_object.c:593-607`),
     and RenkuOS's amdgpu is built without it (M3 note). The change matters once
     write-combining is on, and for other drivers and cards.
3. **`5a98163` RADV offers the surface** (R6 §2.1): `VK_USE_PLATFORM_RENKU` added to RADV's
   gate (`src/amd/vulkan/radv_wsi.h:16-18`), and `.RENKU_surface` to its instance table
   (`radv_instance.c:202-231`), as lavapipe got.
   - This gives RADV `VK_KHR_surface`, `VK_KHR_swapchain`, present-id and present-wait.
   - DXVK refuses a device without `VK_KHR_swapchain`.

## 2. What needs no change, and why

- **The copy's queue.** On GFX9 and newer, RADV copies each frame on a private SDMA queue
  (`radv_wsi.c:41-91`). The present's semaphore crosses from the application's queue to that
  one. The SDMA 7 queue and sync objects passed M4's gate. `RADV_DEBUG=nodma` keeps the copy
  on the application's queue (`radv_wsi.c:55`, `radv_instance.c:70`), so the gate runs with
  it first.
- **Present-wait** needs timeline semaphores (R6 §2.5). RADV offers them on this kernel
  (M5 §4.1, `vulkaninfo`).
- **Mesa's DRM-only WSI code** is compiled into this RADV, because it is built with libdrm
  (M5 §2). It never takes over from the RenkuOS back end:
  - At swapchain creation it tests for dma-buf sync files. The test exports a buffer as a
    dma-buf, and the node refuses PRIME (M4 §3.5). Every failure in that test becomes
    `VK_ERROR_FEATURE_NOT_PRESENT` (`wsi_common_drm.c:95-180`). So no dma-buf semaphore is
    made.
  - CPU images have no dma-buf. So acquire uses Mesa's signalled dummy sync
    (`wsi_common_drm.c:240-241`), which is correct with change 1.
- **Vsync** is app_server's job. The back end's FIFO paces presents by the refresh interval;
  it does not wait for the retrace. With the compositor on, app_server shows the window's
  bitmap through page flips on amdgpu's vblank (plan step A1). The tearing test checks that.

## 3. Security

No kernel code changes, so no new kernel interface and no new threat (R9).

- A program's frames go into its own bitmaps through its own app_server connection, as with
  lavapipe.
- The PRIME refusal stays as it is: Mesa's fallback is taken, nothing fakes success.
- A copy that fails, or a lost device, is reported to the program (change 1). Nothing is
  shown in its place.

## 4. Tests

- **Built on the VM, 2026-12-14:**
  - RADV from the branch (`build-radv`, no warnings);
  - lavapipe from the same branch (`build-lvp`), configured as the recipe's lavapipe, without
    libdrm. Its six warnings are in files these changes don't touch.
- **The probes:**
  - `probes/m6-present`: the person's `vksurfaceprobe`, which tested the back end on lavapipe
    when it was written. It is copied unchanged.
  - `probes/m6-tear`: moving bars for a person to watch, with the frame count and the longest
    gap between presents.
- **On the VM, 2026-12-14** (nightly hrev60072+2416, lavapipe, its own screen):
  - `vksurfaceprobe`: 34 of 34 on the installed lavapipe, and 34 of 34 in each of three runs
    on the branch's lavapipe. So the back end changes don't alter lavapipe.
  - `m6_tear 3` on the branch's lavapipe: 181 of 181 frames in 3.00 s, 60.3 a second, longest
    gap 17.1 ms. A screenshot shows the three bars
    (`captures/2026-12-14-m6/vm/m6-tear-lavapipe.png`, untracked).
- **Next, on the card,** with the person at the screen. RADV is used through `VK_DRIVER_FILES`,
  with nothing installed:
  1. `vksurfaceprobe` with `RADV_DEBUG=nodma`;
  2. `vksurfaceprobe` without it;
  3. `m6_tear`, with the compositor on, while the person watches.
- **The load:** one small window for about six seconds, about 200 presents of a clear and a
  copy each.

## 5. Not verified

- Nothing here has run on the card.
- Whether RADV's SDMA copy and its semaphore between queues work on this kernel. M4 tested
  SDMA and sync objects separately, through libdrm, not through RADV's WSI.
- How fast the CPU copy into the bitmap is at large window sizes. Not measured.
- R6 §2.5's present counter, and zero-copy (Z1, R6 §3.2), are later steps.
