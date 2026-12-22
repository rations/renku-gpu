# Progress

Where the AMD work stands, by milestone ([ARCHITECTURE.md](ARCHITECTURE.md) §10.2). Each
item points to its design note in [design/](design/README.md), which has the evidence, the
security notes and what is not verified. Nothing here has been submitted to RenkuOS yet: the
pull requests come once everything works.

The hardware is an AMD Radeon RX 9060 XT (Navi 44, RDNA 4, 1002:7590), on RenkuOS
hrev60072+2416 for the milestones below. Since 2026-12-22 the machine runs hrev60072+3426, where the
desktop, cursor, buffers, submission, buffer sharing, Vulkan presenting, OpenGL and video were
checked again, once each, and passed. "Seen by the person" means someone at the machine watched it happen.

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
- **Not tested:** safe mode, and the screen saver with the new driver.

## Known problems

- **Rendering:** in Way of the Hunter 2, whole objects (small firs, shrubs, rocks, logs) draw
  white beside correct neighbours. Which ones changes from run to run, and stays the same
  within a run. They are correct with the same game on Linux on the same card. The cause is
  not known; a vkd3d-proton workaround that seemed to fix it does not.
- **The game crashes sometimes** with an access violation in its own code, in about half of
  the runs, at two or more places. No GPU error is logged when it does. The cause is not known.
- **Wine reported no processor cores on RenkuOS,** so programs may have sized their thread pools
  wrongly. Fixed in Wine 12.0~rc2 REVISION 5. In the one run since, of about 6 minutes, the game
  drew everything correctly and didn't crash; more runs are needed before calling either fixed.
- **RenkuOS reports AMD threads as cores:** a 6-core, 12-thread Ryzen 5 5600X shows as 12 cores. The
  kernel doesn't read the processor's threads-per-core field (cpuid 0x8000001e). Not fixed yet.
- **app_server:**
  - after an app_server restart without a reboot, framebuffers fail with EACCES (A1 §7);
  - app_server holds back a window that draws exactly in step with the retrace (A1 §8.7).
- **The build VM:** GNU ld sometimes fails with "No space left on device" when the disk is
  not full. Running the build again works. The cause is not found.

## The parts, and where they go

**Kernel side** (pull requests to RenkuOS/Source, later):
- The amdgpu add-on: Linux 7.3's amdgpu, the compatibility layer, the RenkuOS driver and the
  KMS accelerant.
- The `generic/gpu` module and its tests.
- app_server changes: direct-mode refusal (A4), and a dragged bitmap shown with the software
  cursor (A2).

**Userland** (recipes for RenkuOS/RenkuOSPorts, later):

| Package | State |
|---|---|
| `libdrm` 2.4.134 | **New recipe:** core and `libdrm_amdgpu` for RenkuOS |
| `ffmpeg9` 9.1 | **New recipe:** FFmpeg 9.1 built with Vulkan (video decode and encode) |
| `vulkan_loader` 1.4.369, REVISION 4 | Sorts physical devices as on Linux |
| Mesa 26.3.1 | RADV, radeonsi on amdgpu, the RenkuOS WSI changes and the overlay's temperatures are on a Mesa branch. **A recipe that builds RADV and radeonsi is still to be made.** |
| Wine 12.0-rc2, REVISION 3 | Wine port: wineserver waits with kqueue; raw mouse motion for games; pointer clip, move and hide |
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

1. **The game with Wine 12.0~rc2 REVISION 5,** repeated: longer, back to the main menu, and without
   the vkd3d-proton workaround; then five launches and a 30-minute session.
2. **If white objects come back:** one run with Mesa 26.3.1 plus upstream's fix 877dc3f0, then the
   same RADV version on Linux on the same card, to tell a Mesa fault from a RenkuOS one.
3. **The game's crash:** the code around the crash addresses, if the runs above don't settle it.
4. **The open app_server items**, then controllers (kernel USB).
5. **The licensing decisions above, then the pull requests,** once everything works.
