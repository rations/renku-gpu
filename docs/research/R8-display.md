# R8. Display: modes, several monitors, hotplug, vsync and scanout, for every recent card

**Question** (research plan §4, R8; ARCHITECTURE.md §8.4): what the display goal needs on
RenkuOS:

- the accelerant interface and app_server: several screens, hotplug, the retrace, and
  idumych's compositor;
- amdgpu's display code through the compatibility layer: Linux's KMS core, and kernel
  floating point;
- a KMS-based display path against a display interface per driver;
- NVIDIA: NVKMS and `nvidia-drm`;
- scanning out swapchain images.

**Status: first pass written 2026-12-04, corrected the same day** (§10). The first pass
missed RenkuOS's own multi-monitor design proposal, in RenkuOS/PlanAndGovernance. §10 reads
it and changes §7's recommendation. From sources only. Nothing was built or run for this
note. What is cited is fact. What is marked *option* or *recommended* is a design
proposal, for the user to decide (ARCHITECTURE.md §12).

**Sources,** as pinned in [SOURCES.md](../SOURCES.md):

- `renkuos-source`, with `src/kits/game` added to its sparse checkout for this note;
- `linux-7.3`, `libdrm-2.4.134`, `mesa-26.3.1`;
- `open-gpu-kernel-modules-620.85.02` (ogkm);
- `openbsd-src`, `drm-kmod-6.14`.

Paths without a clone name are in `renkuos-source`.

## 0. Answers in short

- **RenkuOS drives one screen today, with no hotplug.**
  - app_server opens one graphics device and one accelerant (§1.2). Its `VirtualScreen` can
    hold several screens, but "works only for single screen configurations".
  - Asking app_server for a second screen always answers "none".
  - The accelerant hooks have no notion of a second output or of a monitor being plugged
    in (§1.1).
- **Vsync already has a consumer.** idumych's compositor waits on the accelerant's retrace
  semaphore and flips between two pages (§1.3). Its fallback timer and its wait timeout are
  fixed at 16,667 µs, which is 60 Hz.
- **Linux's KMS interface covers the whole goal.** Its parts:
  - modes from EDID;
  - CRTCs, planes and connectors;
  - atomic commits;
  - vblank and flip events read from the device;
  - framebuffers from GPU buffers with tiling modifiers;
  - hotplug, signalled out of band (§2).

  amdgpu's display code gives the RX 9060 XT's display engine (DCN 4.0.1):
  - 4 CRTCs and 4 hotplug lines;
  - per CRTC, a primary plane and a cursor plane;
  - up to 3 overlay planes;
  - GFX12 tiling modifiers with and without compression;
  - variable refresh, HDR metadata and colour properties (§3).
- **Hotplug needs a RenkuOS replacement for Linux's uevent,** as both BSDs made their own
  (§2.3).
- **Kernel floating point: RenkuOS x86_64 already preserves FPU and SSE state** around
  interrupts and on entry from user mode. Its kernel and add-ons aren't built with
  `-mno-sse`. So `kernel_fpu_begin`/`kernel_fpu_end` should need little more than to mark
  the section. This is from reading, and needs a run to confirm (§4, P4).
- **NVIDIA:**
  - NVKMS is MIT-licensed. It has a kernel API that `nvidia-drm` turns into a Linux KMS
    driver (MIT, 18,784 lines).
  - With the DRM core that amdgpu's layer already carries, `nvidia-drm` would put NVIDIA
    behind the same KMS interface as amdgpu (§5).
- **Scanout from GPU memory:**
  - Mesa's WSI already allocates scanout-capable swapchain images and exports them as
    dma-bufs (§6).
  - RenkuOS lacks a way to hand such a buffer from an application to app_server, which
    would own the displays.
  - Its Unix sockets can pass descriptors; app_server's ports can't.
- ***Recommended, corrected* (§10): implement the RenkuOS team's proposed accelerant "head
  API" over KMS for amdgpu and over NVKMS for NVIDIA, and propose the additions that GPU
  scanout needs to that proposal.** That replaces §7's first recommendation, which was for
  app_server to speak KMS itself. §7 is kept below for the record. The first recommendation
  read:
  - Each output becomes a `Screen` with its own vblank.
  - Hotplug and scanout use KMS directly.
  - The same code serves amdgpu and NVIDIA.
  - Accelerants stay for drivers without KMS (VESA, the EFI framebuffer, radeon_hd's older
    cards, intel_extreme).
  - A small KMS accelerant keeps `BWindowScreen` working.

  This changes ARCHITECTURE.md's provisional "one accelerant over KMS".

## 1. What RenkuOS has

### 1.1 The accelerant interface

- **What it has** (`headers/os/add-ons/graphics/Accelerant.h`):
  - the mode hooks (`:38-56`);
  - the retrace semaphore (`:35`);
  - cursor hooks (`:61-64`);
  - engine synchronisation (`:67-72`);
  - 2D acceleration (`:75-81`).
- **It describes one display.** `display_mode` is one timing, one colour space and one
  virtual size (`:114-123`). Its `flags` field is the only room for anything more: "Some
  drivers use this for dual head related options" (`:121-122`). `monitor_info` is marked
  "experimental new Haiku API" (`:165-183`).
- **Not in the interface:**
  - a way to name an output or count them;
  - a hotplug notification;
  - a way to set a mode on an output other than the one the driver chose;
  - a framebuffer that isn't the driver's own;
  - a tiling layout.

  Hooks from `B_ACCELERANT_PRIVATE_START` on are free for a driver's own use (`:82`).

### 1.2 app_server: one card, one screen

- **One device, one accelerant.**
  - `ScreenManager::_ScanDrivers`: "Eventually we will loop through drivers until one
    can't initialize in order to support multiple monitors. For now, we'll just load one
    and be done with it" (`src/servers/app/ScreenManager.cpp:218-220`, `:226-232`).
  - `AccelerantHWInterface::Initialize` opens the first device under `/dev/graphics` whose
    accelerant loads (`drawing/interface/local/AccelerantHWInterface.cpp:209-222`).
  - It skips `vesa` and `framebuffer` while there are other devices (`:261-262`), and falls
    back to them only when none works (`:310-317`).
- **The multi-screen layer is there, but stops at one.**
  - `VirtualScreen` keeps a list of screens with their frames
    (`src/servers/app/VirtualScreen.h:68-75`). But `AddScreen` takes its drawing engine and
    `HWInterface` from the last screen added: "this works only for single screen
    configurations" (`VirtualScreen.cpp:163-167`).
  - `RemoveScreen` is "not implemented yet (config changes when running)" (`:216-220`).
  - The frame of all screens is their widths side by side: "TODO compute virtual size
    depending on the actual screen position!" (`:236-238`).
  - It has a "TODO: can we have a multiplexing HWInterface as well?"
    (`VirtualScreen.h:31-33`).
- **The client side asks, and gets one screen.** `BScreen` walks the screens with
  `AS_GET_NEXT_SCREEN_ID` (`src/kits/interface/PrivateScreen.cpp:174-180`, `:251-254`).
  app_server answers: "TODO: for now, just say we're the last one"
  (`src/servers/app/ServerApp.cpp:3160-3171`).
- **Screen changes reach windows.** `Desktop::_ScreenChanged` sends `B_SCREEN_CHANGED` to
  the windows on that screen (`src/servers/app/Desktop.cpp:4379`, `:4403-4414`). That is the
  path a hotplugged screen would also take.

### 1.3 The retrace today

- **idumych's compositor:**
  - It builds the screen from the windows' buffers "at most once for every refresh of the
    screen, and after the vertical retrace where the driver can wait for it"
    (`src/servers/app/Compositor.h:26-41`).
  - It waits with `WaitForRetrace(kFrameInterval)` (`Compositor.cpp:324`), where
    `kFrameInterval` is 16,667 µs (`:36`).
  - Without a retrace semaphore, it paces itself by that same interval (`:332-337`).
- **Page flipping** (commit `8a826147`):
  - app_server makes the virtual height two screens and a row, when the driver can move
    the display (`AccelerantHWInterface.cpp:627-633`).
  - `PresentRegion` copies the frame to the hidden page and flips to it with
    `B_MOVE_DISPLAY` (`:1604-1632`).
  - It tells the kernel debugger's console where the shown page is (`:1642-1644`).
- **How drivers give a retrace:**
  - intel_extreme releases a semaphore from its vblank interrupt
    (`src/add-ons/kernel/drivers/graphics/intel_extreme/intel_extreme.cpp:73-80`, `:131`).
  - radeon_hd's accelerant has no vblank interrupt. A thread polls the first display's CRTC
    position and wakes the waiters at the blank
    (`src/add-ons/accelerants/radeon_hd/accelerant.cpp:336-341`, `:350-404`). When nothing
    is shown, it keeps waiters going at about 60 Hz.
- **Only one display is followed.** radeon_hd uses `gDisplay[0]` (`accelerant.cpp:353`).
  Its mode hooks say "TODO: multi-monitor? For now we set the mode on the first display
  found" (`mode.cpp:181-182`, and seven more such lines in that file).

### 1.4 Hotplug today

- **Nothing reaches app_server.**
  - `ScreenManager` watches for node monitor messages, but "TODO: handle notification"
    (`ScreenManager.cpp:279-280`).
  - intel_extreme receives the hotplug interrupt, and only logs and acknowledges it
    (`intel_extreme.cpp:169-176`, `:186-190`).
- **A device can signal its user through `select`.** Device hooks include `select` and
  `deselect` (`headers/os/drivers/Drivers.h:32-35`, `:51-52`).
- **A device can pass descriptors to another team** over Unix sockets (R4 §3).

### 1.5 Programs that drive the accelerant themselves

`BWindowScreen` (the game kit) does the following:

- asks app_server for the accelerant's path (`AS_GET_ACCELERANT_PATH`,
  `src/kits/game/WindowScreen.cpp:952`);
- loads it into the application (`:972-979`) and clones it (`B_CLONE_ACCELERANT`,
  `:988-999`);
- calls its mode, display-move and 2D hooks directly (`:350`, `:416`, `:763-777`).

app_server answers with its `HWInterface`'s path (`ServerApp.cpp:3834-3860`). So any display
path keeps an accelerant that can be cloned, for these programs.

### 1.6 The kernel debugger's screen

- **The console needs a kernel address.** The on-screen kernel debugger draws into a frame
  buffer that app_server names with `_kern_frame_buffer_update`
  (`AccelerantHWInterface.cpp:708-710`). The kernel refuses a user address there
  (`src/system/kernel/debug/frame_buffer_console.cpp:565-573`).
- **Address 0 restores the boot loader's frame buffer** (`:433-438`). After a driver has
  reprogrammed the display, that memory may no longer be what is shown.

## 2. Linux's KMS interface, as a display server uses it

### 2.1 The calls

| Purpose | ioctl (`linux-7.3/include/uapi/drm/drm.h`) | libdrm (`libdrm-2.4.134/xf86drmMode.c`) |
|---|---|---|
| Become the display owner | `SET_MASTER`, `DROP_MASTER` (`:1127-1128`) | `drmSetMaster` |
| Turn on atomic and universal planes | `SET_CLIENT_CAP` (`:1108`), `DRM_CLIENT_CAP_UNIVERSAL_PLANES`, `DRM_CLIENT_CAP_ATOMIC` (`:825`, `:841`) | `drmSetClientCap` |
| Ask for capabilities | `GET_CAP` (`:1107`): `DRM_CAP_ADDFB2_MODIFIERS` (`:757`), `DRM_CAP_TIMESTAMP_MONOTONIC` (`:725`), `DRM_CAP_ASYNC_PAGE_FLIP` (`:732`), `DRM_CAP_CRTC_IN_VBLANK_EVENT` (`:776`) | `drmGetCap` |
| List CRTCs, connectors, encoders | `MODE_GETRESOURCES` (`:1196`) | `drmModeGetResources` (`:164`) |
| A connector's state, modes and EDID | `MODE_GETCONNECTOR` (`:1203`), `MODE_GETPROPBLOB` (`:1209`) | `drmModeGetConnector` (`:613`), `drmModeGetPropertyBlob` (`:733`) |
| Planes and their formats and modifiers | `MODE_GETPLANERESOURCES`, `MODE_GETPLANE` (`:1249-1250`), `MODE_OBJ_GETPROPERTIES` (`:1253`) | `drmModeGetPlaneResources` (`:1216`), `drmModeObjectGetProperties` (`:1270`) |
| A framebuffer from a GPU buffer | `MODE_ADDFB2` (`:1252`), `MODE_RMFB` (`:1222`) | `drmModeAddFB2WithModifiers` (`:281`) |
| A simple CPU buffer | `MODE_CREATE_DUMB`, `MAP_DUMB`, `DESTROY_DUMB` (`:1246-1248`) | |
| Set modes and planes, flip | `MODE_ATOMIC` (`:1256`), `MODE_CREATEPROPBLOB` (`:1257`); the older `MODE_SETCRTC` (`:1198`), `MODE_PAGE_FLIP` (`:1223`) | `drmModeAtomicCommit` (`:1516`), `drmModePageFlip` (`:1100`) |
| Vblank | `CRTC_GET_SEQUENCE`, `CRTC_QUEUE_SEQUENCE` (`:1191-1192`), `WAIT_VBLANK` (`:1189`) | `drmCrtcQueueSequence` |
| Hand an output to another program | `MODE_CREATE_LEASE` (`:1268`) | `drmModeCreateLease` |

Mesa's `VK_KHR_display` back end is a working KMS client built on these calls
(`mesa-26.3.1/src/vulkan/wsi/wsi_common_display.c`):

- it imports a swapchain image (`drmPrimeFDToHandle`, `:1803`) and makes a framebuffer of it
  with its modifier (`drmModeAddFB2WithModifiers`, `:1823`);
- it commits atomically (`:3016`);
- it queues vblank events (`:2785`) and reads them (`drmHandleEvent`, `:2135`).

### 2.2 Vblank and flip events

- **The kernel side:** the driver calls `drm_crtc_handle_vblank` from its interrupt
  (`linux-7.3/drivers/gpu/drm/drm_vblank.c:1998`). Completed flips and vblank requests
  become events (`drm_crtc_send_vblank_event`, `:1147`; `drm_send_event`,
  `drm_file.c:835`).
- **The program side:** the program reads the events from the device (`drm_read`,
  `drm_file.c:540`) and waits for them with `poll` (`drm_poll`, `:624`). libdrm's
  `drmHandleEvent` is a plain `read` of the descriptor (`libdrm-2.4.134/xf86drmMode.c:1032-1045`).
- **On RenkuOS:** the layer maps these onto the device's `read` and `select` hooks
  (§1.4). A display server then waits for each output's vblank on one descriptor per card.
  That is what idumych's compositor needs in place of the single retrace semaphore.

### 2.3 Hotplug

- **Linux:** `drm_kms_helper_hotplug_event` sends a uevent and tells the in-kernel clients
  (`linux-7.3/drivers/gpu/drm/drm_probe_helper.c:733-736`). The uevent is
  `kobject_uevent_env` with `HOTPLUG=1` (`drm_sysfs.c:444-451`; per connector
  `:463-476`). Display servers learn of it through udev, as Mesa's display back end does
  (`wsi_common_display.c:3611-3633`). After the event, the program reads the connectors
  again.
- **The BSDs replace the uevent with their own notification:**
  - OpenBSD: `knote_locked(&dev->note, NOTE_CHANGE)`
    (`openbsd-src/sys/dev/pci/drm/drm_linux.c:1784-1793`), which a program watches with
    kqueue's `EVFILT_DEVICE` (`drm_drv.c:1894-1900`);
  - FreeBSD: `devctl_notify("DRM", "CONNECTOR", "HOTPLUG", ...)`
    (`drm-kmod-6.14/drivers/gpu/drm/drm_sysfs.c:76-85`).
- ***Option*** **for RenkuOS:** the layer's `drm_sysfs_hotplug_event` marks the device
  changed and wakes `select` on the same descriptor the vblank events come from.
  - The display server needs no second channel.
  - A connector ID can be delivered as an extra event type that only RenkuOS uses.
  - Plain KMS programs that don't know it would read only standard events.

### 2.4 Who owns the display

Only the DRM master can set modes. Other programs open the render node (R1). One master per
card is the display server. For `BWindowScreen` (§1.5) or a full-screen program, the master
can hand over an output with a lease (`MODE_CREATE_LEASE`) or drop master for a while.

## 3. What amdgpu's display code gives

All paths here are in `linux-7.3/drivers/gpu/drm/amd/display/`.

- **Outputs per display engine** (`amdgpu_dm/amdgpu_dm.c:2823-2862`):

  | DCN versions | CRTCs | Hotplug lines |
  |---|---|---|
  | 2.0.2, 3.0.0 | 6 | 6 |
  | 2.0.0, 3.0.2 | 5 | 5 |
  | 2.0.3, 3.0.3 | 2 | 2 |
  | 1.0.x, 2.1.0, 3.0.1, 3.1.x, 3.2.x, 3.5.x, 3.6.0, **4.0.1**, 4.2.x, 6.0.0 | 4 | 4 |

  - The RX 9060 XT's display is DCN 4.0.1 (R3 §1.3).
  - amdgpu then sets the CRTC count to what the display core reports, `max_streams`
    (`amdgpu_dm.c:2348-2350`).
  - DCN 4.0.1 has 4 timing generators (`dc/resource/dcn401/dcn401_resource.c:705-716`).
- **Planes:**
  - one primary plane per CRTC (`amdgpu_dm.c:2360-2378`);
  - overlay planes up to `max_slave_planes` (`:2392-2411`), which is 3 on DCN 4.0.1
    (`dcn401_resource.c:2099-2101`);
  - a cursor plane per CRTC (`amdgpu_dm/amdgpu_dm_crtc.c:764`).

  How many overlays actually appear on the card was not seen.
- **Scanout layouts:**
  - GFX12 tiling with DCC compression at three block sizes, then without compression, at
    256K, 64K, 4K and 256B (`amdgpu_dm/amdgpu_dm_plane.c:962-992`);
  - linear for every chip (`:1040`);
  - linear only, for the cursor (`:999-1002`).

  These are the modifiers a swapchain image must use to be scanned out (§6).
- **Properties:**
  - variable refresh (`vrr_capable` on the connector, `amdgpu_dm_connector.c:3318`;
    `VRR_ENABLED` on the CRTC, `linux-7.3/drivers/gpu/drm/drm_mode_config.c:526`);
  - HDR output metadata (`amdgpu_dm_connector.c:3315`), colour space (`:3305`, `:3309`) and
    maximum bits per colour (`:3293`);
  - degamma, colour matrix and gamma (`amdgpu_dm_crtc.c:809-812`);
  - per plane: blending, alpha, z-order, rotation and a colour pipeline
    (`amdgpu_dm_plane.c:2138-2268`).
- **Interrupts:**
  - vblank and flips come from `dm_crtc_high_irq` (`amdgpu_dm/amdgpu_dm_irq.c:2175-2185`);
  - hotplug comes from `handle_hpd_irq_helper`, which ends in
    `drm_kms_helper_connector_hotplug_event` (`:1348`, `:1398`).

  Both reach §2.2 and §2.3 unchanged, through the layer's interrupt glue.

## 4. Kernel floating point on RenkuOS (P4, by reading)

**What the display code needs:**

- DC brackets its floating-point code with `kernel_fpu_begin`/`kernel_fpu_end`, with
  preemption off (R3 §8.3).
- That code is compiled with `CC_FLAGS_FPU`, which is `-msse -msse2` on x86
  (`linux-7.3/arch/x86/Makefile:87`; `dc/dml2_0/Makefile:27`).

**What RenkuOS x86_64 does:**

- **Builds without `-mno-sse`.** The kernel's x86_64 flags are `-mcmodel=kernel`,
  `-mno-red-zone` and `-fno-omit-frame-pointer` (`build/jam/ArchitectureRules:445-455`),
  with no flag turning SSE off. So the kernel and its add-ons may already contain SSE
  instructions from the compiler.
- **Saves a program's FPU state on every entry from user mode,** into the thread
  (`src/system/kernel/arch/x86/64/interrupts.S:359-367`).
- **Saves the FPU state around an interrupt taken in kernel mode,** on the stack, and
  restores it after the handler (`interrupts.S:309-332`). The reschedule that preempts a
  kernel thread happens inside that handler (`arch/x86/arch_int.cpp:238`, `:276-279`). So a
  preempted kernel thread gets its FPU state back when it runs again.
- **Doesn't swap FPU state in the context switch itself** (the swap is 32-bit only,
  `arch_thread.cpp:253-255`). The x86_64 calling convention doesn't preserve SSE registers
  across calls anyway.

  *Correction (2026-12-04, [M0 note](../design/M0-shared-core.md) §7):* the x86_64 context
  switch does keep each thread's MXCSR and x87 control word
  (`headers/private/kernel/arch/x86/64/cpu.h:13-40`). A syscall saves no floating-point state
  and resets no control register, so kernel code in a syscall runs with the program's MXCSR;
  `kernel_fpu_begin` on RenkuOS has to load the default, as Linux's does.
- **Covers SSE and AVX in the saved state** (`arch_cpu.cpp:1688-1708`).

**So, on x86_64,** `kernel_fpu_begin`/`kernel_fpu_end` would need little more than to
disable preemption, as DC already does around them. *Not verified by running.* P4 becomes a
short test: a kernel add-on that computes with SSE in a thread under load, with interrupts
and a user program using SSE at the same time, and checks every result.

**Other architectures:** this note covers x86_64 only. ARM64 RenkuOS is not covered, since
both test cards are on x86_64.

## 5. NVIDIA: NVKMS and `nvidia-drm`

- **NVKMS,** `src/nvidia-modeset` in ogkm, MIT-licensed
  (`src/nvidia-modeset/kapi/interface/nvkms-kapi.h:2-3`). It has two interfaces:
  - an ioctl interface for programs, 60 ioctls from `NVKMS_IOCTL_ALLOC_DEVICE` to
    `NVKMS_IOCTL_ENABLE_VBLANK_SEM_CONTROL`, among them mode setting, flips, cursors and
    LUTs, and events (`src/nvidia-modeset/interface/nvkms-api.h:208-267`);
  - a kernel API for other kernel modules, `NvKmsKapiFunctionsTable` (`nvkms-kapi.h:673`).
    It has:
    - displays and connectors (`getDisplays` `:869`, `getDynamicDisplayInfo` `:924`, which
      carries the EDID, `:570`);
    - memory import and surfaces (`importMemory` `:971`, `createSurface` `:1142`);
    - an atomic-style `applyModeSetConfig` (`:1224`);
    - event interest (`:825`), with display-change events (`nvkms-api.h:3202-3216`);
    - vblank interrupt callbacks (`registerVblankIntrCallback`, `:1678`).
- **NVKMS's Linux glue** is `kernel-open/nvidia-modeset` (3,240 lines). Below it is an OS
  interface of 32 `nvkms_*` functions (`nvidia-modeset-os-interface.h`). That is the part a
  RenkuOS port writes, as for the RM (R2).
- **`nvidia-drm`** (`kernel-open/nvidia-drm`, 18,784 lines, MIT, `nvidia-drm-drv.c:4`) is a
  Linux KMS driver built on that kernel API (`nvidia-drm.c:47`). It turns NVKMS display
  changes into `drm_kms_helper_hotplug_event` (`nvidia-drm-drv.c:789-804`). FreeBSD ports
  it (`freebsd-ports/graphics/nvidia-drm-kmod/pkg-descr:1`).
- **Two ways for RenkuOS:**
  - **N1: NVKMS and `nvidia-drm`,** on the DRM core of amdgpu's compatibility layer. NVIDIA
    then speaks the same KMS interface as amdgpu, and one display path serves both. The
    NVIDIA package then depends on the layer's DRM core, and `nvidia-drm`'s Linux needs
    would have to be measured, as P1 did for amdgpu.
  - **N2: NVKMS's own ioctls,** with an NVIDIA-only display path in app_server.
  - *Recommended: N1,* for one display path. It is to be measured before the NVIDIA
    milestone (M9).
  - **Decided 2026-12-04: N2** (the user; ARCHITECTURE.md §12, 8a).

## 6. Scanning out swapchain images

### 6.1 What Mesa does on Linux

- **Native images:** with a display server that takes modifiers, the swapchain images are
  the GPU's own images. They are allocated with a modifier from the server's list, and
  exported as dma-bufs (`mesa-26.3.1/src/vulkan/wsi/wsi_common_drm.c:579-640`, `:760-800`).
- **The buffer blit is the fallback:** Mesa uses it only when the server gives no
  modifiers and the device has no scanout flag, or the GPU is another one
  (`wsi_drm_image_needs_buffer_blit`, `:910-922`).
- **Implicit and explicit sync** are both handled there (`:771-775`).
- **The display server then has these choices:**
  - flip the image onto a plane (full screen, or an overlay);
  - compose it with the GPU;
  - copy it.

### 6.2 What RenkuOS needs for it

- **A path for the buffer from the application to app_server.** On Linux it is a dma-buf
  descriptor over a socket. RenkuOS can pass descriptors over Unix sockets (R4 §3), but
  app_server talks to applications over ports, which don't carry descriptors. R6's Z1
  shares memory as areas (R6 §3.2). That suits CPU composition in system memory, not VRAM
  that the display scans out. *Options:*
  - a Unix socket beside the port link, only for buffers;
  - a kernel call that passes a descriptor to another team through a port message;
  - a buffer handle that the layer's DRM device resolves for the master, as GEM's old
    `flink` names do. That last one is a weaker security model.
- **NVKMS passes surfaces the same way.** A client grants a surface to a descriptor of
  `/dev/nvidia-modeset` and "should pass the file descriptor over a UNIX domain socket" to
  the client that acquires it (`open-gpu-kernel-modules-620.85.02/src/nvidia-modeset/interface/nvkms-api.h:2650-2672`;
  the request structures carry an `fd`, `:2714-2730`). So with N2 (§5), NVIDIA's buffers
  also travel as descriptors.
- **app_server as the KMS master,** to make a framebuffer of the buffer and put it on a plane
  (§2.1).
- **Waiting for the render to finish** before the flip: atomic commits take an in-fence per
  plane (`IN_FENCE_FD`), which is a sync file. That ties to the sync objects of
  ARCHITECTURE.md Decision 5.
- **A modifier list from app_server to the WSI,** from the planes' `IN_FORMATS` (§3). This
  is the `VK_RENKU_surface` back end's job (R6), as Wayland's dma-buf feedback is on Linux.

### 6.3 Steps

1. **Full screen:** a Vulkan program's swapchain image on the primary plane, flipped on
   vblank, with no copy (M8's first gate).
2. **Windows:** a window's image on an overlay plane, while it fits the plane limits; GPU
   composition otherwise.
3. **Lavapipe and CPU drawing** keep R6's paths.

## 7. The options for the display path

| | **D1: one KMS accelerant** (ARCHITECTURE.md's provisional choice) | **D2: app_server speaks KMS** (*recommended*) | **D3: a display interface per driver** |
|---|---|---|---|
| What | A RenkuOS accelerant over libdrm, behind the existing hooks, with private hooks for outputs and hotplug | A new `HWInterface` in app_server over libdrm, one `Screen` per output, sharing one descriptor per card | Each driver has its own kernel interface and accelerant, as radeon_hd does |
| Several monitors | Needs private hooks, and one accelerant per output or a multiplexing one: the interface is single-display (§1.1) | One `HWInterface` per output; `VirtualScreen`'s list already holds them (§1.2) | Per driver |
| Hotplug | Private hook plus a thread in the accelerant | Read from the KMS descriptor (§2.3) | Per driver |
| Vsync | Retrace semaphore per output, through private hooks | Each output's vblank event, per screen | Per driver |
| Scanout of GPU buffers | Doesn't fit `frame_buffer_config` | Framebuffers and planes directly (§6) | Per driver |
| NVIDIA | Same accelerant with N1 | Same code with N1 | A second interface |
| `BWindowScreen` | Works | Needs a small KMS accelerant for it, or a lease (§1.5, §2.4) | Works |
| Drivers without KMS | Unaffected | Keep `AccelerantHWInterface` | Unaffected |

**Why D2:**

- **The accelerant hooks would become a wrapper.** They describe one display and its own
  frame buffer. Every display goal would go through private hooks, which turn the
  accelerant into an RPC layer over libdrm inside the same app_server team.
- **app_server's own structure already has the right pieces:**
  - `VirtualScreen`'s list of screens;
  - `ScreenChanged` to windows;
  - the compositor's retrace wait.
- **The libdrm port is needed anyway,** for RADV (Decision 2).
- **Drivers without KMS keep today's path:** VESA, the EFI framebuffer, radeon_hd's GFX8 and
  older cards, intel_extreme and virtio.

**What D2 means in app_server** (RenkuOS/Source pull requests):

- **`ScreenManager`:** finds the KMS devices, and makes a screen per connected output. It
  adds and removes screens on hotplug (`ScreenManager.cpp:218-232`, `:279-280`).
- **`VirtualScreen`:**
  - each screen keeps its own `HWInterface` and drawing engine (`VirtualScreen.cpp:163-167`);
  - screens have positions (`:236-238`);
  - `RemoveScreen` works (`:216-220`).
- **`AS_GET_NEXT_SCREEN_ID`:** walks the screens (`ServerApp.cpp:3160-3171`).
- **The compositor:**
  - it paces each screen by that screen's vblank, not by a 16,667 µs constant
    (`Compositor.cpp:36`, `:324`);
  - with outputs at different refresh rates, it needs one frame loop per screen, or one
    driven by the fastest;
  - it flips with atomic commits, not `B_MOVE_DISPLAY`.
- **The kernel debugger's console:** gets a kernel mapping of the shown framebuffer (§1.6).
  The layer can provide one, since it maps VRAM in the kernel.
- **Screen preferences per monitor:** `src/preferences/screen` was not read for this note.

## 8. P5: what the screen shows while amdgpu takes over (by reading)

- **Before amdgpu:**
  - the screen shows the firmware's frame buffer;
  - the boot loader passes it to the kernel's console;
  - the `framebuffer` driver offers it to app_server as a last resort (§1.2, §1.6).
- **When amdgpu starts,** it removes conflicting firmware framebuffers first
  (`aperture_remove_conflicting_pci_devices`, R3 §8.2; ARCHITECTURE.md §2.2), then programs its own display. On
  RenkuOS, the layer's version of that call has two jobs:
  - point the kernel console away from the firmware's memory, or at amdgpu's framebuffer
    once there is one;
  - make sure app_server is not using the `framebuffer` device.

  *Not read:* when RenkuOS loads a `/dev/graphics` driver relative to app_server's start.
  That decides whether amdgpu starts before app_server opens a device, or because it opens
  one.
- **What the screen shows between the two** is for P5 to see on the card.
- **Found later (2026-12-12, M1 §3.18.4 step 2):** the second job is a safety matter, not
  only the picture's. On the RX 9060 XT amdgpu reserves none of the firmware framebuffer's
  VRAM, so its page tables could lie under app_server's mapping. M1 keeps that VRAM
  reserved, as radeon_hd's render node does, so the old picture stays usable until amdgpu
  shows its own.

## 9. Not verified

- **Kernel floating point:** read, not run (§4).
- **The overlay count and the exact modifier list** on the RX 9060 XT: read from the source,
  not queried on the card (§3).
- **`nvidia-drm`'s Linux API needs** on RenkuOS: not measured (§5).
- **How RenkuOS loads graphics drivers** relative to app_server's start (§8).
- **Screen preferences** and the `BScreen` kit beyond `PrivateScreen.cpp` (§7).
- **Whether two copies of one accelerant can be loaded in one team** with separate state:
  this matters for D1 and was not read.

## 10. Correction: RenkuOS's multi-monitor proposal (added 2026-12-04)

The first pass missed `renkuos-planandgovernance/multi-monitor-design.md` (pin `9ed3893`). It
is a design by the RenkuOS team for the same goal on the app_server side: "draft for team
review, 2026-10-30. Owner: Kevin Adams" (`:3`). It is not in `DECISIONS.md` yet. Its decisions
"are open to challenge in the thread, and if the thread agrees they become an entry in
DECISIONS.md" (`:23-24`).

### 10.1 What it proposes

- **Goals** (`:40-48`):
  - independent displays, each with its own mode, power state and brightness;
  - one desktop across them;
  - windows that straddle displays;
  - mirroring;
  - hotplug, with remembered layouts;
  - existing applications unchanged, gcc2 binaries included;
  - everything up to the drivers testable in QEMU.

  Two or more graphics cards at once are out of scope for now (`:54`).
- **The same reading of today's code as §1:**
  - one accelerant;
  - `AddScreen` overwriting;
  - `AS_GET_NEXT_SCREEN_ID` answering "not found";
  - the accelerant API at version 1 with no display ID;
  - radeon_hd driving CRTC 0 only (`:71-80`).

  Its line numbers are against an older `main`, `a12ec47176` (`:6`).
- **A head API in the accelerant,** as optional new hooks from `0x500` on, with
  `B_ACCELERANT_VERSION` kept at 1 (`:258-342`). The hooks cover:
  - the head count and head info;
  - each head's EDID, modes and preferred mode;
  - a check of a whole configuration, then setting it;
  - a frame buffer config per head;
  - DPMS, brightness and indexed colours per head;
  - `B_HEAD_RETRACE_SEMAPHORE` and `B_HEAD_HOTPLUG_SEMAPHORE`;
  - cursor hooks per head.
- **The version 1 hooks keep working on the primary head,** "This keeps `BWindowScreen` and
  other programs that clone the accelerant working" (`:265-267`).
- **The whole layout is checked before anything is set,** because heads share PLLs and
  memory bandwidth (`:142-151`, `:269-271`). It takes this from Linux's atomic `TEST_ONLY`
  (`:177-179`).
- **The surfaces:** each enabled head scans out "its own surface, allocated by the driver"
  (`:272-274`). The driver reports hotplug by releasing a semaphore (`:275`).
- **One `/dev/graphics` entry per card,** not per connector (`:336-338`).
- **In app_server** (`:344-370`):
  - an `AccelerantDevice` per card;
  - a `Screen` per enabled head, with its own front buffer, cursor and retrace semaphore;
  - one canvas in main memory that all windows draw into;
  - each display copies its part of the canvas to its front buffer.
- **Hotplug** (`:506-528`):
  - interrupt, then semaphore;
  - then a watcher thread that re-reads the heads and restores a stored layout per monitor
    set;
  - debounce, and rescue of windows from a display that went away.
- **The first drivers** are `virtio_gpu`, `radeon_hd` and `intel_extreme` (`:32`), in seven
  phases (`:596-610`).
- **Its open questions include** overlays, "Keep them on the primary head in version 1
  (proposed)" (`:629-630`).

### 10.2 What this changes

- **The single-display objection to an accelerant (§7) is answered by the proposal.**
  - Several heads, per-head retrace, hotplug and a check-then-commit layout call are all in
    its head API.
  - The version 1 hooks stay for `BWindowScreen`.
- **A KMS-backed accelerant maps onto the head API directly:**

  | Head API hook | KMS calls |
  |---|---|
  | head count and info | connectors from `MODE_GETRESOURCES` |
  | EDID and modes | `MODE_GETCONNECTOR` |
  | check, then set | atomic commit with `TEST_ONLY`, then a real commit |
  | per-head retrace semaphore | a vblank event, turned into a release |
  | hotplug semaphore | the hotplug notification of §2.3 |

  An NVKMS-backed accelerant maps onto the same hooks through NVKMS's ioctls (§5). That fits
  the user's choice N2.
- **Working with the proposal is likely to be accepted upstream.** It is the RenkuOS team's
  own direction for app_server, and D2 would be a second, competing multi-monitor design
  inside app_server. This is a judgement, not a fact from a source.
- **What the proposal doesn't cover, and the display goal needs:**
  - **Scanout of a program's GPU buffer** (M8). The proposal's surfaces are allocated by the
    driver and filled from the canvas by a CPU copy (`:272-274`, `:359-366`). Showing a
    swapchain image needs a hook that sets a head's surface, or a plane's, to a buffer from
    another team, together with the buffer-passing path of §6.2 and an in-fence.
  - **Overlay planes per head:** the proposal keeps them on the primary head for now.
  - **Vsync for a program's own frames:** the per-head retrace semaphore covers the
    compositor. A Vulkan program presenting to a head would also need flip completion.
  - **Variable refresh and HDR:** not in the proposal.
  - **Several cards at once:** out of its scope, as above. It is needed when an AMD and an
    NVIDIA card sit in one machine.

  These would be proposed to the proposal's thread as additions, by the person, in the
  proposal's own form.

### 10.3 Corrected recommendation

***Recommended:*** **one accelerant per KMS driver family that implements the proposal's
head API.**

- **amdgpu:** a KMS accelerant over the RenkuOS libdrm.
- **NVIDIA:** an NVKMS accelerant (N2).
- **app_server:** follows the proposal's design. It is not given a KMS `HWInterface` of its
  own.
- **The scanout additions above** are offered to the proposal as hooks, before M8.

Compared with D2, this gives up nothing the goal needs, provided the additions are accepted.
If they aren't, D2 stays the fallback for scanout.

### 10.4 Not verified

- **The current state of the proposal's discussion,** which happens in a forum thread
  (`:4`). That thread is not in a local clone.
- **Whether any head-API code exists** on a branch. The proposal names none for app_server.

## Licences of the sources drawn on

- **RenkuOS/Source:** MIT (`Accelerant.h:1-3`; idumych's compositor, `Compositor.h:1-3`).
- **Linux DRM uapi headers:** MIT. amdgpu's display code: the MIT permission notice. Linux's
  `drm_probe_helper.c`, `drm_sysfs.c`, `drm_vblank.c` and `drm_file.c` are read for facts.
- **libdrm and Mesa's WSI:** MIT.
- **NVKMS, its kernel API and `nvidia-drm`:** MIT (§5).
- **OpenBSD's and FreeBSD's drm:** read for facts only.
