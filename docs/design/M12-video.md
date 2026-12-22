# M12 (plan step H): video decode and encode on the card

Copyright 2026, rations.

The RX 9060 XT has a video engine, VCN 5.0.0, and a JPEG decoder, JPEG 5.0.0. Both are off
in the port today (patch 0002, M1 §4.5). This note plans turning them on, and the userland
that uses them: RADV's Vulkan Video, FFmpeg 9.1 over it, then the media kit. Steps 1 to 6
are built and pass on the card (§6.1); the media kit (§7.3) is not started.

Sources:
- RenkuOS at `c661e7e8` (`renkuos-source`);
- RenkuOSPorts at `e4b0339e` (`renkuosports`);
- Linux 7.3 (`linux-7.3`);
- linux-firmware 20261124 (`linux-firmware-20261124`);
- Mesa 26.3.1 (`mesa-26.3.1`);
- FFmpeg 9.1, 8.1.3 and 6.1.6 (`FFmpeg-9.1`, `FFmpeg-8.1.3`, `FFmpeg-6.1.6`);
- Vulkan-Headers 1.4.369 (`Vulkan-Headers-1.4.369`).

## 0. In short

- **The kernel side is built already.** Every VCN and JPEG file is in the add-on's object
  list (`objects.tsv`), compiled and linked. Only patch 0002 kept the blocks off. H drops
  VCN and JPEG from that patch (§7.2) and adds one firmware file.
- **Mesa needs no code.** RADV turns Vulkan Video on by itself once the kernel reports the
  decode queue (`radv_video.c:105-108`). Which codecs it is built with is the person's
  choice (§7.1).
- **FFmpeg 9.1, built with Vulkan, is the test tool and the media kit's way in.** The person
  chose it on 2026-12-15: the newest release, with the Vulkan headers declared in its
  recipe.
- **The media kit's FFmpeg plugin** gets GPU decoding, with the software decoder kept as
  the fallback. That is a RenkuOS change, and comes after the tests pass.
- **mpv** needs nothing for the tests. A Vulkan output for it comes later, with G2.

## 1. What the card has

- **Discovery adds `vcn_v5_0_0` and `jpeg_v5_0_0`** for VCN 5.0.0
  (`amdgpu_discovery.c:2948-2951`). M1's bring-up log listed both as disabled by patch 0002
  (M1 §6.1, bits 8 and 9).
- **The codecs the kernel reports** for VCN 5.0.0 (`soc24.c:50-72`, through
  `AMDGPU_INFO_VIDEO_CAPS`):

  | | Decode | Encode |
  |---|---|---|
  | H.264 | up to 4096×4096, level 52 | up to 4096×4096 |
  | H.265 | up to 8192×4352, level 186 | up to 8192×4352 |
  | VP9 | up to 8192×4352 | no |
  | AV1 | up to 8192×4352 | up to 8192×4352 |
  | JPEG | up to 16384×16384 | no |

- **The firmware is one file,** `amdgpu/vcn_5_0_0.bin` (`amdgpu_vcn.c:65`, `:94`), in the
  pinned linux-firmware (`WHENCE:3000`). It is 440,400 bytes, with SHA-256
  `9a0ab35bf157c835cbbc4a207ba819ea0111e2a65fe7f8c20910ffff3122f903`. The PSP loads it into
  the card with the others (M1 §5). JPEG has no file of its own.

## 2. The kernel

### 2.1 What changes

1. **Patch 0002 stops turning VCN and JPEG off.** It keeps UVD and VCE off, which this
   card doesn't have. JPEG must be on for VCN to be powered (§7.2).
2. **`install-driver.sh` adds `vcn_5_0_0.bin`** to its list of pinned files, with its
   SHA-256.
3. **Nothing else is planned.** Every symbol VCN calls already links. What is not known is
   how the layer behaves when they run (§2.2). That is found on the card, and fixed there.

### 2.2 What VCN uses from the layer, at run time

Read in `amdgpu_vcn.c` and `vcn_v5_0_0.c`. These are the first runs of each path:
- **an idle timer:** after each job, a delayed work item gates the engine after 1 s idle
  (`VCN_IDLE_TIMEOUT`, `amdgpu_vcn.h:78`; `amdgpu_vcn.c:497-500`). Starting a job cancels it
  with `cancel_delayed_work_sync` (`:509-510`). The layer's workqueue has this
  (M1 §3.16.3).
- **power gating through the SMU,** on every first job and every idle timeout.
- **the VIDEO power profile:** while a job runs, amdgpu asks the SMU for its video
  workload profile, and drops it again when idle (`amdgpu_vcn.c:414-432`, `:434-450`).
  This is amdgpu's own power management, as on Linux. Nothing in the tests sets clocks,
  power or fans (AGENTS.md §6).
- **one ring per engine,** `vcn_unified_0`, which carries decode and encode jobs
  (`vcn_v5_0_0.c:101-104`, `:166`). Its ring and IB tests run at start, as GFX's and SDMA's
  do.
- **ring reset** after a hung job (`vcn_v5_0_0_ring_reset`, `:1214`, set at `:1260`), the same recovery
  path M4 checked for GFX.

## 3. Security

Read in `vcn_v5_0_0.c` and `amdgpu_jpeg.c`.

- **A video job runs in the program's own GPU VM.** The unified ring has VM ring functions
  (`vcn_v5_0_0_unified_ring_vm_funcs`, `:1232`), so a job reaches only that program's
  buffers. This is the same isolation as GFX and SDMA (M3, M4).
- **The video firmware parses the bitstream,** so a hostile video file is input to AMD's
  firmware, as it is on Linux. The kernel doesn't check what is inside a video job; Linux
  doesn't either. The defence is the VM above, plus the ring reset if the engine hangs.
- **JPEG jobs are checked by the kernel:** `amdgpu_jpeg_dec_parse_cs` refuses any packet
  but register writes to allowed registers and no-ops (`amdgpu_jpeg.c:566-605`). The port
  keeps that check unchanged (AGENTS.md §9).
- **Submission is M4's ioctl,** whose failure paths M4 tested: bad sizes, handles,
  pointers and another team's objects. H adds no ioctl.
- **What H tests on the card:** a damaged video file decodes, or fails, with no hang
  (§6).

## 4. Mesa

- **RADV turns video on** when the kernel reports a decode queue that can write memory
  (`radv_video.c:105-108`). With patch 0002 in place there is none, so RADV offers no video
  today.
- **The codecs are a build option,** `video-codecs` (`meson.options:726-728`). The default
  is `all_free`: AV1, VP9, MPEG-2 and JPEG. H.264, H.265 and VC-1 are left out as patent
  codecs (`meson.build:457-459`). RenkuOSPorts' Mesa recipe doesn't set the option
  (`mesa-26.3.1.recipe:114-122`), so it gets the default. §7.1 is the person's decision.
- **RADV's extensions follow the codecs and the kernel's table:** `KHR_video_decode_av1`,
  `_h264`, `_h265`, `_vp9`, and `KHR_video_encode_av1`, `_h264`, `_h265`
  (`radv_physical_device.c:802-827`).
- **RADV doesn't use the JPEG block.** Only radeonsi's VA-API decoder does
  (`si_video_dec.c`). RenkuOSPorts has no libva.

## 5. FFmpeg 9.1

- **Why 9.1:** the person's choice (2026-12-15). It is also the newest release, and it
  fits RADV.
  - FFmpeg 6.1.6, the media kit's today, decodes AV1 only through a Mesa-only extension
    (`VkVideoDecodeAV1CapabilitiesMESA`, `libavcodec/vulkan_decode.c:666`). RADV 26.3.1
    doesn't offer it.
  - FFmpeg 6.1.6 has no Vulkan encoders and no VP9. 8.1.3 and 9.1 have both
    (`libavcodec/vulkan_encode_{h264,h265,av1}.c`, `vulkan_vp9.c`).
- **The installed FFmpeg has no Vulkan.** The card's `libavutil.so.58` (ffmpeg6 6.1.6-1)
  doesn't name `libvulkan` anywhere. `configure` turns Vulkan on only when it finds the
  headers (the autodetect list: `FFmpeg-6.1.6/configure:1934`, `FFmpeg-9.1/configure:2158`), and the recipes don't declare them.
- **A new recipe, `ffmpeg9-9.1`,** made from `ffmpeg8-8.1.3.recipe`:
  - `devel:vulkan_headers` in BUILD_REQUIRES, the package
    `vulkan_headers-1.4.369.recipe:17-18` provides. FFmpeg 9.1 needs 1.3.277 or newer
    (`configure:7713-7715`). That package installs no `vulkan.pc`, so `configure` checks
    the header itself (`:7714-7715`).
  - `--enable-vulkan`, so that a build without the headers fails, instead of quietly
    leaving Vulkan out.
  - Nothing added at run time: FFmpeg opens `libvulkan.so.1` with `dlopen`
    (`libavutil/hwcontext_vulkan.c:727`). RenkuOS has it from the loader package.
- **Built on the VM** as a test package, and installed on the card the way the graphics
  packages were. Its RenkuOSPorts pull request waits until everything works.

## 6. Tests and the gate

**The gate (M12):**
- each codec RADV offers decodes the test clips on the card frame for frame as FFmpeg's
  software decoder does (`-f framemd5`, the same checksums);
- each encoder makes a file that FFmpeg's software decoder reads, with a PSNR against the
  source of at least 35 dB average, at a 4 Mbit/s target. FFmpeg's CPU encoders give
  42-45 dB on the same source (`testsrc2`, 1080p, 30 frames per second, 2 s) at their
  defaults, and x264 38.9 dB at about 2.5 Mbit/s (FFmpeg 7.1.6, 2026-12-16). A broken
  encoder gives well under 20 dB. The frames are paired by index, not by time: Matroska's
  1 ms timestamps don't divide 1/30 s, and pairing by time mismatched every other frame
  even for a lossless file;
- the engine gates again when idle: power back to idle within a few seconds after the job.

**Steps:**
1. **The driver,** with VCN on: the syslog shows `vcn_v5_0_0` started, its firmware
   loaded with the pinned SHA-256, and the ring tests passing.
2. **`vulkaninfo`** lists the video extensions and the video queue.
3. **Decode:** 2 s clips, 1080p, of H.264 High, HEVC Main and Main 10, VP9 profiles 0
   and 2, and AV1 main at 8 and 10 bits, then a 1 s HEVC clip at 3840x2160. Those are the
   profiles Mesa's VCN decoder offers on VCN 5.0.0 (`src/amd/common/ac_video.c:288-346`).
   `tools/video-clips.sh` makes them from FFmpeg's generated pattern, so no outside file
   is needed. RenkuOSPorts' FFmpeg has no H.264, HEVC or AV1 software encoder (only
   libvpx), so they are made on another system's FFmpeg and copied over, with their
   SHA-256.
   - The Vulkan run asks for Vulkan frames and downloads them. FFmpeg falls back to
     software decoding without a word when no hardware format matches (FFmpeg 9.1
     `fftools/ffmpeg_dec.c:1376`). hwdownload takes only hardware frames
     (`libavfilter/vf_hwdownload.c:44`, `:61`), so a fallback fails the run instead of
     passing it. Checked on the VM, whose lavapipe has no video queue: every Vulkan step
     failed, and every software half decoded all its frames.
4. **Encode:** `h264_vulkan`, `hevc_vulkan` and `av1_vulkan`, from `testsrc2` uploaded to
   the GPU. `tools/video-test.sh` runs steps 3 to 6 on the card.
5. **A damaged clip:** a decode clip with bytes overwritten. It may decode wrongly or fail,
   but the machine must not hang, and later decodes must still be right.
6. **The load:** a few seconds of decoding at a time, with pauses between, and
   temperatures read before and after. Light.

**Not tested here:** the media kit's path (§7.3), and JPEG decoding (no user, §4).

### 6.1 Result on the card

Run 2026-12-16, once, on the RX 9060 XT (1002:7590), RenkuOS hrev60072+2416, amdgpu
started by hand from a boot that did not start it:
- The PSP took the VCN0_RAM list (status 0), the `vcn_unified_0` and `jpeg_dec` rings came
  up, and amdgpu started.
- RADV lists decode H.264, H.265, AV1 and VP9, and encode H.264, H.265 and AV1, on one
  decode queue and one encode queue.
- `video-test.sh all` with FFmpeg 9.1: 12 of 12 passed.
  - Decode matched the software decoders on every frame of all 8 clips (2160p H.265,
    10-bit AV1, H.265 and VP9 among them).
  - Encode PSNR: H.264 41.8 dB, H.265 42.0 dB, AV1 42.3 dB.
  - The damaged H.264 stream decoded, with no hang and no kernel message, and a good clip
    still matched after it.
- Edge and junction 31-33 °C, memory 54 °C (its idle reading), fan 0 RPM, 2-6 W.

## 7. The person's decisions

1. **Patent codecs in Mesa:** H.264 and H.265 decode and encode need
   `-Dvideo-codecs=all`, or a list naming them. Mesa leaves them out by default for
   patent reasons (§4). The card supports both, and most video is H.264 or H.265.
   Whether RenkuOS ships them is a licensing question for the person and the RenkuOS
   team. It is not a technical question. **Answered 2026-12-15:** every codec in the
   test builds on the card (`-Dvideo-codecs=all`). What the RenkuOSPorts recipe ships is
   decided before its pull request.
2. **JPEG 5.0.0: on or off.** Nothing on RenkuOS would use it (§4).
   - On is Linux's behaviour.
   - Off means one less engine that programs can reach. The kernel's check (§3) would
     guard it if it were on.
   - Recommended: off until a user exists, such as a VA-API port. It is one line in patch
     0002 either way.
   - **Answered 2026-12-15:** off for now.
   - **Changed 2026-12-16: on, as Linux runs it.** With JPEG off, VCN never started on the
     card. `is_vcn_enabled()` is false when any VCN or JPEG block is invalid
     (`drivers/gpu/drm/amd/pm/swsmu/amdgpu_smu.c:238-250` in `linux-7.3`), so
     `smu_dpm_set_vcn_enable()` returns 0 without powering VCN (`:260-264`). The PSP then
     refused the VCN0_RAM list (0xFFFF3024) and the ring test timed out. Linux on the same
     card runs JPEG on. The person chose JPEG on over patching that check. JPEG 5.0.0 needs
     no firmware file. The kernel's check (§3) guards its jobs.
3. **The media kit:** its FFmpeg plugin builds against FFmpeg 6.1 today
   (`build/jam/repositories/HaikuPorts/x86_64:68`). GPU decoding there needs the plugin
   moved to FFmpeg 9 (API changes not yet read), plus a Vulkan device with the software
   decoder as the fallback, as the plugin's `h264_wave511` hook does
   (`AVCodecDecoder.cpp:363-373`, `:400-423`). Recommended: after the FFmpeg tests pass on
   the card, as its own note. **Answered 2026-12-15:** after the FFmpeg tests pass.
