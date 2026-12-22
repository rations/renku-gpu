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
- **On the card, RADV presents correctly** (§4.2). `vksurfaceprobe` passes with and without
  `RADV_DEBUG=nodma`, and the person saw RADV's moving bars with the compositor off.
- **Installed, RADV is the default.** With libdrm, RADV and a Vulkan loader that sorts devices
  installed as non-packaged files, programs pick the card by themselves, and both probes pass
  after a reboot (§4.2).
- **With the compositor on, the window shown is wrong for RADV and lavapipe alike.** That is
  app_server's compositor (plan step A1), not this step (§4.3). The gate's vsync half waits
  for it.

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
  With the compositor off, app_server copies each changed rectangle to the screen at once,
  with no wait for the retrace (`HWInterface::Invalidate`, `CopyBackToFront`,
  `src/servers/app/drawing/HWInterface.cpp:454-518` in `renkuos-source`). So any window can
  tear there, whichever driver drew it (§4.3).

## 3. Security

No kernel code changes, so no new kernel interface and no new threat (R9).

- A program's frames go into its own bitmaps through its own app_server connection, as with
  lavapipe.
- The PRIME refusal stays as it is: Mesa's fallback is taken, nothing fakes success.
- A copy that fails, or a lost device, is reported to the program (change 1). Nothing is
  shown in its place.

## 4. Tests

### 4.1 Built, and on the VM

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

### 4.2 On the card

RX 9060 XT (1002:7590), nightly hrev60072+2416, 2026-12-14. The driver, module and libdrm
installed for M4. RADV from `build-radv` and both probes were copied to a test folder, with
checksums checked; nothing was installed. RADV was chosen per command with `VK_DRIVER_FILES`,
with the M5 test libdrm first on `LIBRARY_PATH`. lavapipe is the installed one. Outputs and
syslogs are in `captures/2026-12-14-m6/card/` (untracked).

- **`vksurfaceprobe`, compositor on:**
  - RADV with `RADV_DEBUG=nodma`: the first run failed 10 of 34, every screen read 000000. The
    screen saver was running (the person). Run again with it off: 34 of 34.
  - RADV without it (the SDMA copy): 34 of 34.
  - lavapipe: 34 of 34.
  - The syslog had only the gpu module's "client of team … freed" for each program.
- **`m6_tear`, compositor on:** every frame presented in each run, at 60 a second, longest gap
  16.7 to 18.0 ms:
  - RADV, 10 s: 601 of 601. The person was not watching.
  - RADV, 20 s: 1201 of 1201. The person saw the bars move right a little, then stay still.
  - lavapipe, 20 s, twice: 1201 of 1201 each. The second time, the person saw an all-white
    window.
- **`m6_tear 20`, compositor off** (set in Appearance, then a reboot):
  - RADV: 1191 of 1191 in 20.01 s, one gap of 176.9 ms, right after the desktop came up. The
    person saw the window flash white, then the bars move left to right.
  - lavapipe: 1201 of 1201, longest gap 16.7 ms. The person saw the bars broken (tearing).
  - RADV again: 1201 of 1201, longest gap 20.7 ms; the long gap did not come back. The person
    saw it smooth.
- **The load:** one 960×540 window for 3 to 20 s at a time, with pauses. The card read 37 to
  43 °C edge, 38 to 45 °C junction, 57 to 62 °C memory, 8 to 24 W, the fan at 0 RPM
  (`/dev/power/amdgpu_thermal`). Nothing set clocks, power or fans.

**Installed** (`tools/userland-install.sh`), compositor off, after a reboot:
- **What was installed** as non-packaged files:
  - the libraries: libdrm and libdrm_amdgpu from the RenkuOSPorts recipe's branch, built with
    the non-packaged prefix, with `amdgpu.ids`;
  - RADV with its manifest. That copy still had the VM's build folders as its RPATH. M10
    §4.3 removed it and reinstalled RADV (6bb012ae, the same code);
  - the Vulkan loader, with RenkuOS added to the platforms that sort physical devices
    (`loader/CMakeLists.txt:103-106`; loader dev tree `f14b06e`).
- **Without the sorting fix,** vulkaninfo listed the card second, after llvmpipe. With it,
  the card comes first.
- **No test settings were used:** the normal `LIBRARY_PATH`, and no `VK_DRIVER_FILES`.
- **`m6_tear 20`:**
  - RADV was picked by itself.
  - 1193 of 1193 frames presented in 20.01 s, with one gap of 144.2 ms at the start.
  - The person saw the bars move smoothly.
- **`vksurfaceprobe`:**
  - 0 failures, on RADV.
  - The person saw it as described: green over red, then blue and larger after the resize.
- **The card:** 38/41/58 °C, 22 W, the fan at 0 RPM.
- **The syslog:**
  - amdgpu's two `optc401_disable_crtc` REG_WAIT warnings at boot. Linux prints them too on
    this card.
  - The gpu module's client-freed lines.

### 4.3 What the card runs show

- **RADV presents:** its frames reach the screen, with and without the SDMA copy, when
  app_server shows the window's bitmap (compositor off).
- **The compositor shows a stale page.** With it on, both drivers' windows were wrong on the
  screen (frozen, or the view's white background), while every frame was presented. So the
  fault is after the back end hands the bitmap to app_server. Filed against plan step A1.
- **Why `vksurfaceprobe` passed with the compositor on:** `BScreen::GetBitmap` has the
  compositor composite the damage, then reads `FrontBuffer()` (`ServerApp.cpp:3647-3653`; at
  hrev60072+3426 it asks for the back buffer when app_server can't reach the front one
  directly),
  which with page flipping is the page being written, `fWritePage`
  (`AccelerantHWInterface.cpp:1576-1581`). That is not always the page on the screen. So the
  probe's screen reads check app_server's page, not the monitor; a person has to watch.
- **Tearing with the compositor off is expected** (§2): nothing waits for the retrace. Both
  back ends pace FIFO by a timer at the refresh interval, so where the copy falls in the scan
  can stay the same for a whole run. One run each tore or not; that does not tell the drivers
  apart.
- **The white flash** when the window opens is the view's background before the first frame.

## 5. Not verified

- That the runs without `RADV_DEBUG=nodma` used the SDMA queue. RADV's code says it does on
  GFX9 and later (`radv_wsi.c:41-91`); no trace of the submissions was taken.
- Why the compositor shows a stale page. §4.3 is read from the source, not traced; step A1
  finds it.
- The gate's vsync half: no tear-free run yet, as that needs the compositor (A1).
- Minimize and restore on RADV were checked only by `vksurfaceprobe`'s screen reads. The
  person watched the installed run (§4.2): it drew, resized and closed as expected.
- With the files installed:
  - a lavapipe-only program, chosen with `VK_DRIVER_FILES`, was not run;
  - booting with "Disable user add-ons" was not tried. Read from the source: the
    non-packaged libraries are then not loaded, so lavapipe is used.
- How fast the CPU copy into the bitmap is at large window sizes. Not measured.
- R6 §2.5's present counter, and zero-copy (Z1, R6 §3.2), are later steps.
