# Progress

Where the AMD work stands, by milestone ([ARCHITECTURE.md](ARCHITECTURE.md) §10.2). Each
item points to its design note in [design/](design/README.md), which has the evidence, the
security notes and what is not verified. Nothing here has been submitted to RenkuOS yet: the
pull requests come once everything works.

The hardware is an AMD Radeon RX 9060 XT (Navi 44, RDNA 4, 1002:7590), on RenkuOS
hrev60072+2416 for the milestones below. Since 2026-12-22 the machine runs hrev60072+3426, where the
desktop, cursor, buffers, submission, buffer sharing, Vulkan presenting, OpenGL and video were
checked again, once each, and passed. Since 2026-12-23 it also runs a test kernel with two scheduler
fixes (below). "Seen by the person" means someone at the machine watched it happen.

## Working on the card

| | What works | Note |
|---|---|---|
| M0 | The shared GPU core, `generic/gpu`: firmware loading, device nodes, clients bound to a team, GPU mappings into a team with limits (65,530 mappings per team, as Linux's default) | [M0](design/M0-shared-core.md) |
| M1 | Linux 7.3's amdgpu driver, compiled and started natively in the RenkuOS kernel through a compatibility layer | [M1](design/M1-amdgpu-bringup.md) |
| M2 | The desktop on amdgpu's mode setting (KMS); every mode in the monitor's EDID, plus scaled modes (1920×1080 filling a 4K screen); the mode kept across reboots | [M2](design/M2-display-node.md), [A3](design/A3-modes-on-screen.md) |
| A1 | The compositor's page flips, tear-free, with FIFO vsync tied to the screen's retrace | [A1](design/A1-compositor-flips.md) |
| A2 | Hardware cursor on amdgpu's cursor plane | [A2](design/A2-hardware-cursor.md) |
| A4 | app_server refuses direct mode when the screen's buffer can't be shared, so `BDirectWindow` programs draw through it | [A4](design/A4-direct-windows.md) |
| — | GPU edge, junction and memory temperatures, fan speed and power, read-only, in ActivityMonitor | [GPU temperatures](design/gpu-temperatures.md) |
| M3 | Buffers and GPU virtual memory through a RenkuOS port of libdrm; CPU mappings pinned while mapped, with limits | [M3](design/M3-buffers.md) |
| M4 | Command submission, sync objects, and recovery from a hung queue | [M4](design/M4-submission.md) |
| M5 | RADV (Mesa's Vulkan driver) through Mesa's own Linux path, with small Mesa changes; an offscreen render matches lavapipe | [M5](design/M5-radv.md) |
| M6 | Presenting through `VK_RENKU_surface` (a Vulkan surface for a `BView`; Khronos registered its number, 735), paced by the retrace | [M6](design/M6-presenting.md) |
| M8 (G1) | The GPU writes frames straight into the window's bitmap, without a copy | [M8](design/M8-frames-from-gpu-memory.md) |
| M10 | OpenGL on the GPU through radeonsi on amdgpu, from RenkuOS's EGL driver; GLTeapot and GLInfo run on it | [M10](design/M10-opengl.md) |
| M11 | Buffer sharing by descriptor (PRIME). Wine, DXVK and vkd3d-proton run on RADV: Way of the Hunter 2 (Unreal Engine 5, Direct3D 12) is playable, with Mesa's Vulkan overlay showing the GPU's temperatures | [M11](design/M11-buffer-sharing.md) |
| M12 | Video decode and encode on VCN 5.0.0 through RADV's Vulkan Video: FFmpeg 9.1 passed 12 of 12 tests (H.264, H.265, VP9 and AV1 decode matching the software decoders frame for frame; H.264, H.265 and AV1 encode) | [M12](design/M12-video.md) |

On AMD, OpenGL goes through radeonsi. Zink is planned only for NVIDIA.

## Not done yet

- **M7, several monitors and hotplug.** This waits for a head API in RenkuOS (Decision 8).
- **M8, G2 and G3:** full-screen scanout without a copy, and a compositor that draws with the
  GPU. Both are to be proposed to the RenkuOS team.
- **M9, NVIDIA** (RTX 4060): not started. AMD comes first.
- **The media kit:** GPU decoding needs its FFmpeg plugin moved to FFmpeg 9 (M12 §7.3).
- **Not tested:** safe mode. The screen saver came on once during a game and nothing went wrong,
  but it hasn't been tested by itself.

## Known problems

- **Way of the Hunter 2, white objects and crashes:** none reported in the sessions played to a
  normal end since Wine 12.0~rc2 REVISION 5, which tells programs the processor's cores (before,
  it reported none). The longest were 26 minutes (2026-12-22, with the return to the main menu
  where it crashed before) and 24 minutes (2026-12-23). One other run closed itself through its
  normal exit, for a reason not known. All of them had a vkd3d-proton workaround switched on. The
  stability test (five launches and a 30-minute session) is still to do.
- **Medieval Dynasty freezes for 14 to 28 seconds at a time.** The cause found is RenkuOS's file
  system, not the GPU driver (see "Fixes outside the driver"). The game otherwise draws right, at
  60 FPS in its menu.
- **The first scheduler fix has a cost:** it lets a busy low-priority thread wait longer for its turn,
  107 to 215 ms in a test made for this, against 5 to 9 ms before. The pull request has to say so.
- **RenkuOS reports AMD threads as cores:** a 6-core, 12-thread Ryzen 5 5600X shows as 12 cores. The
  kernel doesn't read the processor's threads-per-core field (cpuid 0x8000001e). Not fixed yet.
- **app_server:**
  - after an app_server restart without a reboot, framebuffers fail with EACCES (A1 §7);
  - app_server holds back a window that draws exactly in step with the retrace (A1 §8.7).
- **The build VM:** GNU ld sometimes fails with "No space left on device" when the disk is
  not full. Running the build again works. The cause is not found.

## Speed: Way of the Hunter 2, 2026-12-22 and 23

The numbers and how they were taken are in
[probes/r1-callcost](../probes/r1-callcost/README.md). All in the open world, on the same card and
settings; from the second row on, at the same place:

| | FPS |
|---|---|
| With the first scheduler fix | 18 to 25 |
| And cheaper GPU calls and mappings, and a faster wait in Wine | 27 to 30 |
| And the second scheduler fix | 34 to 36 |
| The same, without Mesa's on-screen overlay | 61 (median; 85% GPU load) |

- **The overlay slowed the game it measured:** the game's threads queue for its one lock. Speed
  is read from Wine's own counter now.
- **In the driver:** a buffer's pages are looked up once instead of at every submission, and a GPU
  mapping beside 16,384 others takes 42 µs instead of 1,868. Loading stalls less.
- **Linux** gave 60 FPS in the open world with the overlay on, probably held there by the display,
  and with another build of Wine. So the two systems haven't been compared fairly yet.

## Fixes outside the driver

The games showed faults in RenkuOS and Wine that affect other programs too. Each fix is a patch of
its own, and the GPU driver doesn't depend on any of them.

| Fix | State |
|---|---|
| Scheduler: a thread that sleeps briefly no longer loses priority | On the test machine |
| Scheduler: a woken thread goes to an idle core if its own is busy | On the test machine |
| Wine: a faster wait between threads (patch 45) | Committed for REVISION 6, not built yet |
| Wine: shared sound streams get a 10 ms period, not the sound card's 53 ms. Medieval Dynasty's sound is clean with it (heard by the person) | Committed for REVISION 6, not built yet |
| BFS: a full journal no longer stops every write until all of it is written back | **Passed its tests on a virtual machine;** next is a real disk. On a slow disk the longest wait is about 1 s with it, 21.6 to 32.5 s without (3 runs each). 496 simulated power cuts lost no file; an earlier version failed one, which led to a further fix. With few writes it adds short waits (0.6 s) that weren't there before, still to be looked into |

## The parts, and where they go

**Kernel side** (pull requests to RenkuOS/Source, later):
- The amdgpu add-on: Linux 7.3's amdgpu, the compatibility layer, the RenkuOS driver and the
  KMS accelerant.
- The `generic/gpu` module and its tests.
- app_server changes: direct-mode refusal (A4), and a dragged bitmap shown with the software
  cursor (A2).
- The two scheduler fixes, and the BFS fix if its tests pass, each as a pull request of its own.

**Userland** (recipes for RenkuOS/RenkuOSPorts, later):

| Package | State |
|---|---|
| `libdrm` 2.4.134 | **New recipe:** core and `libdrm_amdgpu` for RenkuOS |
| `ffmpeg9` 9.1 | **New recipe:** FFmpeg 9.1 built with Vulkan (video decode and encode) |
| `vulkan_loader` 1.4.369, REVISION 4 | Sorts physical devices as on Linux |
| Mesa 26.3.1 | RADV, radeonsi on amdgpu, the RenkuOS WSI changes and the overlay's temperatures are on a Mesa branch. **A recipe that builds RADV and radeonsi is still to be made.** |
| Wine 12.0-rc2, REVISION 5 | Wine port: wineserver waits with kqueue; raw mouse motion for games; pointer clip, move and hide; the processor's cores reported to programs. **REVISION 6 is open:** the faster wait and the sound fix, built once at the end |
| The amdgpu add-on | **Still to be packaged:** a package of its own (see Licensing) |

The graphics packages the work already relies on are in [SETUP.md](SETUP.md).

## Licensing: decisions before any pull request

These are questions for the person and the RenkuOS team. They are not technical questions.

1. **H.264 and H.265 in Mesa.** The test builds use `-Dvideo-codecs=all`. Mesa's default,
   `all_free`, leaves H.264, H.265 and VC-1 out for patent reasons (Mesa 26.3.1
   `meson.build:457-459`; M12 §4, §7.1). The card supports them, and most video uses them.
2. **FFmpeg 9.1:**
   - Its Vulkan H.264 and HEVC encoders and decoders raise the same patent question.
   - The recipe keeps `--enable-libfdk-aac` with `--enable-version3`, as RenkuOSPorts'
     ffmpeg8 recipe does. FFmpeg lists fdk-aac as "nonfree" (`configure:2021-2026`), and
     refuses it only in GPL builds (`:4820`), so this LGPL v3 build accepts it. Whether that
     combination can be redistributed is not settled.
3. **The amdgpu add-on is GPL-2.0 as a whole.** Most of the Linux files are MIT. Some are
   GPL-2.0, among them parts of the DRM core and Linux `lib/` files. On RenkuOS, GPL code is
   allowed only as a loadable add-on in a package of its own, which is the plan. The layer
   and the RenkuOS driver are new code under MIT, except where marked.
4. **Firmware** comes from a pinned linux-firmware release, under AMD's redistributable
   licence.

## Next

1. **Try the BFS fix on a real disk** with Medieval Dynasty, then set it aside as its own patch.
2. **Back to the driver:** merge the speed branches into its main branch.
3. **Wine REVISION 6:** one clean build with both fixes.
4. **The stability test:** a run without the vkd3d-proton workaround, then five launches and a
   30-minute session, without the overlay.
5. **If white objects come back:** one run with Mesa 26.3.1 plus upstream's fix 877dc3f0.
6. **The open app_server items**, then controllers (kernel USB).
7. **The licensing decisions above, then the pull requests,** once everything works.
