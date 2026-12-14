# M10. OpenGL on the GPU

Plan step F (ARCHITECTURE §10.2, M10): an OpenGL program renders on the card. On AMD that is
Mesa's radeonsi on amdgpu, as on Linux; Zink stays the plan for NVIDIA (M5 note, the person's
choice of 2026-12-14). Gate: an OpenGL program renders on the RX 9060 XT, and an offscreen
render matches llvmpipe's.

Sources: `mesa-26.3.1`, `libglvnd-1.7.0`, `libdrm-2.4.134`, `renkuosports` at `e4b0339`
(SOURCES.md). Line numbers are theirs. Patch numbers are those of RenkuOSPorts'
`sys-libs/mesa/patches/mesa-26.3.1.patchset`. In the Mesa dev branch
`renku-26.3.1-amdgpu`, Ian Dumych's patches 9 to 11 are `9701920`, `fc2b99a` and `378d38d`.

## 0. In short

- **The OpenGL path exists already. Only the device it opens changes.**
  - Ian's patch 11 makes RenkuOS's EGL driver create a radeonsi screen, and copies each frame
    into the window.
  - It opens radeon_hd's node, and is built only with `amdgpu-haiku`.
  - This step opens amdgpu's render node through libdrm instead, as RADV does (§1).
- **No kernel change.** radeonsi uses the same node, ioctls and mappings as RADV (§2).
- **No LLVM and no libelf.** radeonsi compiles every shader with ACO, as the recipe already
  builds it (§1.3).
- **On the card, radeonsi renders** (§4.2): the probe's picture matches llvmpipe's, and
  GLTeapot draws at its default 60 fps. Closing GLTeapot showed a separate problem, direct
  windows without the compositor (§5).
- **Installed like RADV, as non-packaged files.** glvnd tries the non-packaged EGL library
  first, so every OpenGL program picks the card. Removing the files gives back the system's
  software Mesa (§4).

## 1. What changes

### 1.1 How a RenkuOS OpenGL program reaches Mesa

- `BGLView` is in glvnd's HGL library. It calls `eglGetDisplay(EGL_DEFAULT_DISPLAY)`,
  `eglCreateWindowSurface` on the view's bitmap hook, and `eglSwapBuffers`
  (`libglvnd-1.7.0/src/HGL/GLView.cpp:173`, `:248`, `:280`).
- glvnd reads vendor files from four folders:
  - the order is `~/config/non-packaged`, `~/config`, `/boot/system/non-packaged`, then
    `/boot/system`, each `add-ons/opengl/egl_vendor.d` (`src/EGL/meson.build:33-40`);
  - within a folder it reads the files in name order (`src/EGL/libeglvendor.c:104`);
  - the first vendor that returns a display is used (`src/EGL/libegl.c:321-327`).
- The system's vendor is Mesa's `libEGL_mesa.so.0`, from the recipe (`mesa-26.3.1.recipe`,
  INSTALL). Its Haiku driver is `src/egl/drivers/haiku/egl_haiku.cpp`. Before patch 11 it
  always made a software screen.

### 1.2 What patch 11 does, kept as it is

- **The screen:** at `eglInitialize`, `haiku_radeonsi_screen_create()` opens
  `/dev/gpu/radeon_hd/0` and calls `radeonsi_screen_create(fd, …)`.
  - It falls back to the software screen without the node, if the screen fails, or with
    `RENKU_RADEONSI=0`.
  - It is compiled only under `HAVE_AMDGPU_HAIKU`.
- **Presenting:** radeonsi has no `flush_frontbuffer`, so at each swap:
  - the back buffer is copied into one of two linear staging textures, in the frame's own
    submission;
  - the previous frame is mapped and copied into a `BBitmap`, which goes to the view through
    `SetBitmap`.
  - That is one frame of latency, and no wait on the GPU per frame. A frame after a pause is
    shown at once.
- **The staging textures** are `PIPE_USAGE_STAGING`. radeonsi puts those in GTT without
  write-combining (`src/gallium/drivers/radeonsi/si_buffer.c:44-48`; STREAM is the one made
  WC, `:40-42`). So the CPU reads them from cached memory, which is what M6 had to arrange
  for Vulkan (M6 note §1, `82616fd`). Nothing to change.
  - Write-combining suits the other direction, the CPU writing and the GPU reading, which is
    why radeonsi uses it for STREAM uploads. A CPU read from WC memory isn't cached.
  - While RenkuOS's amdgpu runs with `X86_PAT` off, amdgpu drops the WC request and every GTT
    buffer is cached (`amdgpu_bo_support_uswc`, `amdgpu_object.c:585-605`, M3 note). The
    choice matters once PAT is on.
  - Removing the copy altogether (zero-copy, R6 §3.2) is plan step G.

### 1.3 The changes (Mesa dev branch)

1. **egl/haiku: radeonsi on amdgpu's render node through libdrm.**
   - **Where:** `haiku_radeonsi.c`, under `HAVE_LIBDRM` (the libdrm build, M5 `d3cab7a`).
   - **Finding the card:** it walks `drmGetDevices2`, as Mesa's surfaceless EGL platform walks
     its device list (`src/egl/drivers/dri2/platform_surfaceless.c:224-246`).
     - It takes each device with a render node.
     - It opens the node `O_RDWR | O_CLOEXEC` and keeps it only if `drmGetVersion` says
       `amdgpu`.
     - It creates the screen. The first that works is used.
   - **The descriptor:** closed after the screen is made, since the winsys keeps its own
     duplicate (`src/gallium/winsys/amdgpu/drm/amdgpu_winsys.c:571`).
   - **Unchanged:** the radeon_hd branch, under `HAVE_AMDGPU_HAIKU`, and `RENKU_RADEONSI=0`.
   - **meson** compiles the file, and links radeonsi into EGL, when radeonsi is built on Haiku
     with either back end.
   - **The rest of `egl_haiku.cpp`** tests one new define, `HAVE_HAIKU_RADEONSI`, in place of
     `HAVE_AMDGPU_HAIKU`.
   - **Several cards** (a choice of this design, not verified): the first amdgpu card in
     libdrm's order. RenkuOS has no way yet to name the one a program wants, as `DRI_PRIME`
     does on Linux. Patch 11 has the same TODO.
2. **meson: radeonsi on Haiku without the radeon winsys or libelf.**
   - **The radeon winsys:** `radeonsi_screen_create` takes the radeon winsys for DRM major 2,
     which is Linux's `radeon.ko` (`src/gallium/drivers/radeonsi/si_pipe.c:331-334`). RenkuOS
     has no such driver. Ian's patch 10 leaves the winsys out for `amdgpu-haiku`. This leaves
     it out on Haiku whichever back end is used.
   - **libelf:** Mesa refuses to build radeonsi without libelf (`meson.build:2148-2155`).
     - It is needed only for ELF shader binaries, which come from LLVM and native compute
       (`si_shader_binary.c:80`, `:321-324`).
     - Without LLVM, radeonsi always uses ACO (`gfx/si_gfx_screen.c:908-913`), and ACO's
       binaries are raw.
     - Ian's `ac_rtld_nolibelf.c` (patch 10) fails each ELF entry point cleanly. It is used
       for any Haiku radeonsi build that has neither LLVM nor libelf.
     - HaikuPorts has a `libelf` 0.8.13, which the recipe doesn't use. Whether Mesa's
       `ac_rtld` works with it is not checked.
3. **Nothing else.**
   - CPU maps go through libdrm_amdgpu's `amdgpu_bo_cpu_map` (`ac_linux_drm.c:971-978`), which
     maps through the node with RenkuOS's `drm_mmap` (libdrm dev tree, `libdrm_macros.h:57-61`;
     `amdgpu/amdgpu_bo.c:464`).
   - So RADV's mapping change (M5 `69f78e1`) has no radeonsi counterpart.
   - Mesa is already built with positive POSIX errors when libdrm is used on Haiku (M5
     `d3cab7a`).

## 2. What needs no change, and why

- **The kernel:** radeonsi asks amdgpu for the same things RADV does: GEM, VA, CS, sync
  objects and CPU maps, through libdrm_amdgpu (M3, M4, M5).
- **libdrm:** the installed one from step E.
- **app_server:** the frame reaches the window as a bitmap, as with software rendering. The
  A1 compositor bug applies here as it does to Vulkan (M6 §4.3).

## 3. Security

No kernel code changes, so no new kernel interface and no new threat (R9).

- **The node:** the EGL driver opens the render node, as any program can today with RADV or
  libdrm. Its objects belong to the program, and are freed when it exits (M3, M4).
- **`RENKU_RADEONSI`** can only turn the GPU off for one program.
- **A failed screen or a lost device** falls back to software, or is reported to the program,
  as in patch 11. Nothing fakes success.

## 4. Build, install and tests

- **Build:** on the VM, from the dev branch, with
  `-Dplatforms=haiku -Degl=enabled -Dglvnd=enabled -Dglx=disabled
  -Dgallium-drivers=llvmpipe,radeonsi -Damd-use-llvm=false -Dvulkan-drivers=
  -Dgallium-rusticl=false`. That is the recipe's own set for x86_64, without lavapipe. llvmpipe
  is kept, so the same library still falls back to software.
- **Install:** `libEGL_mesa.so.0` and `50_mesa.json` are added to the userland stage, under
  `add-ons/opengl/egl_vendor.d`, and installed with `tools/userland-install.sh`.
  - glvnd reads the non-packaged folder first (§1.1), so programs use it.
  - `remove` gives back the system's library.
  - In safe mode the non-packaged libdrm isn't loaded, so this library can't load either, and
    glvnd goes on to the system's. That is read from the source, the same way as for RADV (M6
    §5), and not tried.
- **A probe, `probes/m10-gl`:**
  - It renders a fixed scene offscreen through EGL (a pbuffer, a GLSL shader, so ACO
    compiles), prints `GL_RENDERER` and reads the pixels back.
  - Run once on radeonsi and once with `RENKU_RADEONSI=0` (llvmpipe), its output is compared,
    as M5 compared RADV with lavapipe.
- **On the card, the person watching:**
  - GLInfo shows the renderer;
  - GLTeapot spins, and its frame rate is noted;
  - the temperatures are read.
  - Load: one small window, under a minute.

### 4.1 Built, and on the VM

- **The Mesa dev branch:**
  - `835afaf`: radeonsi on Haiku without the radeon winsys or libelf (§1.3, item 2);
  - `3035fa8`: the EGL driver on amdgpu's render node (§1.3, item 1).
- **The build on the VM** (`build-gl`, the options above, against libdrm's non-packaged
  build):
  - configure found libglvnd 1.7.0, libdrm and libdrm_amdgpu 2.4.134, LLVM 21.1.8 for
    llvmpipe, and no libelf. That gives the one expected warning.
  - It built 1370 of 1370 steps, with 3 compiler warnings, all in upstream files
    (`lp_bld_passmgr.c:190`, `hgl.c:269`, `eglapi.c:1421`).
  - `libEGL_mesa.so.0` needs `libdrm.so.2` and `libdrm_amdgpu.so.1`. Its debug-stripped copy
    is in `captures/2026-12-14-m10/build`, with SHA256SUMS (untracked).
- **`m10_gl` on the VM,** which has no AMD GPU:
  - the system Mesa (llvmpipe) twice: 20,864 pixels each, identical;
  - the new library, through `__EGL_VENDOR_LIBRARY_FILENAMES`: llvmpipe, chosen without a
    message, and identical to the system's picture. So the fallback works.
- **The first version of the probe crashed:** it had no `BApplication`, and Haiku's software
  winsys makes `BBitmap`s, which need app_server (`BBitmap::_InitObject` →
  `AppServerLink`). The probe now makes one, as every `BGLView` program has.

### 4.2 On the card

RX 9060 XT (1002:7590), hrev60072+2416, 2026-12-14, the compositor off. The new library was
copied to a test folder and chosen per command with `__EGL_VENDOR_LIBRARY_FILENAMES`. The
libdrm installed in step E was used. Nothing new was installed then (§4.3 installs it). Outputs are in
`captures/2026-12-14-m10/card` (untracked).

- **`m10_gl`:**
  - **On radeonsi:** `GL_RENDERER` "AMD Radeon RX 9060 XT (radeonsi, gfx1200, ACO, DRM 3.64,
    R1~beta6+development)", OpenGL 4.6 compatibility profile.
  - **Then with `RENKU_RADEONSI=0`:** llvmpipe.
  - **Compared:** 20,864 pixels each; 1,132 differ, by at most 1 in a channel. MATCH.
  - **The card:** 43/46/62 °C, 21 W, the fan at 0 RPM.
- **GLTeapot on radeonsi, 20 s, watched by the person:**
  - It drew. The person saw 60 fps.
  - The present path, through `RENKU_PRESENT_STATS=1`: 60.0 presents a second, each taking
    about 22 µs (map 1, copy 18, `SetBitmap` 3).
  - The 60 is GLTeapot's own "Limit FPS to refresh rate". That option is on by default
    (`src/apps/glteapot/ObjectView.cpp:142`), and makes it wait for the retrace after each
    frame (`:129-130`).
  - The card: 44/47/63 °C, 23 W, the fan at 0 RPM.
- **GLTeapot again, uncapped:** the person unticked "Limit FPS to refresh rate". It ran 25 s
  and was ended from ssh.
  - About 5,000 presents a second (4,946 to 5,016 per 120 frames), each about 17 µs (copy 14,
    `SetBitmap` 3).
  - The card: 44/47/63 °C, 22 then 29 W, the fan at 0 RPM.
- **GLTeapot could not be closed** (the person: it stayed in the Deskbar, and Close did
  nothing). The syslog says "application/x-vnd.Haiku-GLTeapot killed for a problem in
  DirectConnected(): Operation timed out". This is not the GL path. It is §5's
  direct-window conflict.

### 4.3 Installed

RX 9060 XT (1002:7590), hrev60072+2416, 2026-12-14. Outputs are in
`captures/2026-12-14-m10/card-installed` (untracked). The stage is
`captures/2026-12-14-m10/install`: step E's stage, plus the EGL library and its JSON in
`add-ons/opengl/egl_vendor.d`, beside each other (`"library_path" : "./libEGL_mesa.so.0"`).

- **The build's RPATH is gone,** from this library and from RADV's. Both had been linked with
  the VM's build folders as their RPATH, including two in the home folder
  (`.../libdrm-2.4.134-renku/build`). That folder doesn't exist on the card. But a `libdrm.so.2`
  put there would have been loaded by every Vulkan program, and now by every GL program.
  It was removed with meson's own depfixer (`mesonbuild.scripts.depfixer.fix_rpath`), the
  step `meson install` takes and the copy from the build folder had skipped. Neither library
  has an RPATH or RUNPATH now. They find libdrm in `non-packaged/lib` through the normal
  search path. RADV's copy changed from b6082fcc to 6bb012ae, and the EGL library is 81e40b2b.
- **Installed:** `userland-install.sh` remove, copy, install, check. Twelve paths, and the
  installed files match the sums. No reboot.
- **Checked with the normal environment,** no `__EGL_VENDOR_LIBRARY_FILENAMES`, no
  `VK_DRIVER_FILES`:
  - `m10_gl`: radeonsi on the RX 9060 XT, chosen by glvnd from the non-packaged folder. Then
    with `RENKU_RADEONSI=0`: llvmpipe from the same library. Compared: MATCH, the same
    numbers as §4.2. A second radeonsi run matched too.
  - `vulkaninfo --summary`: GPU0 the RX 9060 XT (RADV), GPU1 llvmpipe, as in step E.
  - The card: 35–37/37–40/56–58 °C, 21 W, the fan at 0 RPM.
- **GLInfo, opened by the person** from Tracker (`/boot/system/apps/GLInfo`; the Deskbar's
  Applications menu doesn't list it). Its window, screenshot over ssh, shows "AMD Radeon RX
  9060 XT (radeonsi, gfx1200, ACO, DRM 3.64, R1~beta6+development)", AMD, "4.6
  (Compatibility Profile) Mesa 26.3.1". The syslog shows its GPU client freed after the
  query, and nothing else.
- **Not checked yet:** safe mode.

## 5. Not verified, or open

- **Direct windows can't reach the screen through the KMS accelerant.** This was found with
  GLTeapot, which is a `BDirectWindow`. Without the compositor:
  - **app_server's side:** it hands a direct window the front buffer's area, after making it
    cloneable (`src/servers/app/DirectWindowInfo.cpp:107-113`). The KMS accelerant's
    framebuffer is a kernel-owned area that can't be cloned (M0's team mapping), so the kernel
    refuses. The syslog has "tried to set protection 0x133 on kernel area … (gpu device
    memory)" (`src/system/kernel/vm/vm.cpp:3203`).
  - **The client's side:** `BDirectWindow`'s daemon then can't clone the area. It returns
    without releasing the acknowledgement (`src/kits/game/DirectWindow.cpp:497-503`), and
    app_server kills the program on the timeout (`ServerWindow.cpp:4574-4585`).
  - **Who it hits:** the screen saver was killed the same way earlier that day (the same
    syslog).
  - **The compositor avoids it:** with it on, a direct window gets its own window buffer
    (`ServerWindow.cpp:4544-4557`).
  - **The person chose, 2026-12-14:** app_server stops offering direct mode when the front
    buffer can't be shared, and such programs draw through app_server as usual. The
    compositor (A1) comes later, on top of that. The scanout buffer stays private. This is to
    be researched in app_server first (plan step A).
- **`os_same_file_description` can't answer on RenkuOS.** radeonsi printed "couldn't determine
  if two DRM fds reference the same file description".
  - Linux answers with `F_DUPFD_QUERY` or `kcmp` (`src/util/os_file.c:246-259`). RenkuOS has
    neither.
  - The winsys then treats the two descriptors as different, and keeps a table of handles
    (`amdgpu_winsys.c:358-378`, `:482-489`). That table matters only for handles exported to
    another program, which nothing here does. A RenkuOS answer is open.

- **How this joins Ian's path** is still asked of him (M5 §1). Each build has one back end,
  chosen by `amdgpu-haiku`. Nothing switches between them at run time.
- **Two `libEGL_mesa.so.0` files at once:** whether RenkuOS's runtime_loader hands glvnd the
  already loaded image when the second, with the same name, is opened. glvnd skips a vendor
  whose handle it has seen (`libeglvendor.c:528`), so either way the first one found is used.
  Not tried.
- **Several AMD cards:** §1.3, item 1.
- **The positive-errno question** for the whole Mesa recipe (plan step D) applies here too.
