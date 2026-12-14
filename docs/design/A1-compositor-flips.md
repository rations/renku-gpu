# A1: the compositor's page flips on amdgpu

Plan step A1: app_server's compositor, with page flips on amdgpu's vblank. Tear-free, and a
window that draws every frame (a Vulkan surface) shows every frame. The other half of A1,
tying the Vulkan back end's FIFO pacing to the vblank, follows in §8.

Sources: `renkuos-source` at `c661e7e8` (app_server), the driver tree's `linux/` (Linux 7.3,
`drivers/gpu/drm`), the accelerant `accelerant/kms.cpp`, and the RenkuOS libdrm (2.4.134).

## 1. What was seen

With the compositor on, a window whose view bitmap changes every frame showed a stale
picture (M6 note §4.3). RADV's bars froze after a small move, and lavapipe's window stayed
white, while every frame was presented. On 2026-12-14 the person saw `m6_tear`'s bars jump
back and forth instead of moving.

**On the VM** (QEMU, vmware driver, no second page and no retrace: the compositor copies,
paced by a timer), the same probe ran correctly with the compositor on: the person saw a
white flash, then the bars moving.

**On the card,** with a traced app_server (§6), every second of the RADV run showed:
- 30 frames built, and 30 flips, none failed. The longest flip took 16.6 ms, a whole refresh.
- In 29 of the 30 frames the compositor *held* the window's whole area, 960 × 540 = 518,400
  pixels: it kept what the screen showed there, instead of drawing the window.
- 61 window updates begun, and 61 ended.

On the VM the window was held in 0 to 2 frames a second.

## 2. Why

1. The accelerant's `MOVE_DISPLAY` is a *blocking* atomic commit that moves the plane's
   source rectangle (`kms.cpp:913-936`, `commit(request, 0)`). A blocking commit returns
   after the flip has happened (`drm_atomic_helper.c:2278-2317`: `commit_tail` runs before it
   returns). So each flip takes up to one refresh.
2. app_server's compositor presents with its own lock held (`Compositor.cpp:390-407`,
   `BAutolock _(fLock)` around `PresentRegion`). So the lock is held for that whole refresh.
3. A window's update needs the same lock to begin: `_BeginUpdate` takes it to note the
   region being redrawn (`Window.cpp:2286-2297`). So each update begins the moment a flip
   ends, which is also when the compositor builds its next frame (`Compositor.cpp:296-308`).
4. While a window is updating, the compositor keeps what the screen shows in that region,
   for up to 100 ms (`Compositor.cpp:524-547`, `Window.cpp:65`, `:444-452`), so that no
   half-drawn window is seen. A view bitmap set every frame starts a new update every
   frame (`ServerWindow.cpp:2089-2095`). So the window was almost always held.
5. The compositor also waits for the next retrace after the flip has finished
   (`Compositor.cpp:306-308`), so the screen gets at most one frame in two: 30 a second.

Nothing in app_server needs to change for this. Its `PresentRegion` expects a driver's
`MOVE_DISPLAY` to only request the flip, and the retrace wait to separate frames
(`AccelerantHWInterface.cpp:1528-1533`). The other accelerants' `MOVE_DISPLAY` program the
scanout start and return (`intel_extreme/mode.cpp:1026-1044`). Linux compositors flip with
non-blocking commits and wait for the flip's event.

## 3. The change (the accelerant only)

1. **A framebuffer for each page.** app_server asks for a mode twice as high, plus one row,
   for its second page (`AccelerantHWInterface.cpp:594-600`), and flips with
   `MOVE_DISPLAY(0, 0)` and `MOVE_DISPLAY(0, height)` (`:1552`). The accelerant adds two
   framebuffers over the same buffer, one for each page: the second at offset
   height × pitch.
   - amdgpu takes a framebuffer's offset into its scanout address
     (`amdgpu_dm_plane.c:1133`, `:1143-1144`).
   - For a linear buffer, the offset and the pitch must be multiples of 256 bytes
     (`amdgpu_display.c:1081-1100`, `:1209-1212`). The pitch already is, since today's
     framebuffer is accepted, so the offset is too.
   - A flip then changes only the plane's `FB_ID`. To amdgpu's display core, a new source
     position is a medium update (`dc/core/dc.c:2965-2972`). A new address alone is a fast
     one, which is what Linux compositors' flips are.
   - Any other `MOVE_DISPLAY` start, or no page framebuffers, falls back to the present
     way: one framebuffer, and a source position.
2. **Non-blocking flips.** A flip is committed with `DRM_MODE_ATOMIC_NONBLOCK` and
   `DRM_MODE_PAGE_FLIP_EVENT`. The commit runs on Linux's `system_dfl_wq`
   (`drm_atomic_helper.c:2313-2316`), which the layer carries
   (`layer/src/linux/workqueue.c:341-342`, `:3383`).
   - DRM refuses a non-blocking commit while the last one hasn't flipped, with `-EBUSY`
     (`drm_atomic_helper.c:2381-2403`). So before a flip, the accelerant waits for the last
     one's event, for at most 50 ms. On `-EBUSY`, or if no event came, it commits blocking:
     slower, but correct.
   - Mode sets and DPMS stay blocking (`commit_head`). A blocking commit waits for the
     commits before it (`drm_atomic_helper_wait_for_dependencies`), so a pending flip is
     never overtaken.
3. **The retrace semaphore comes from events.** The retrace thread becomes an event loop on
   the node:
   - it asks for one vblank event at a time (`drmWaitVBlank` with `DRM_VBLANK_EVENT`);
   - it waits with `select`, then reads with `drmHandleEvent`;
   - a vblank wakes the waiters, unless a flip is pending;
   - a flip's event wakes them, and ends the pending flip.

   So while a flip is pending, the compositor's wait ends when the flip has happened, never
   before. It then writes only to the page that has just left the screen.

   The thread is started by the first flip as well as by the retrace hook. Otherwise no one
   would read the flip events, and the file's event space would run out: DRM then refuses
   the commit (`drm_atomic_uapi.c:1452`, `drm_file.c:666-667`).

## 4. Security

The accelerant runs in app_server, the node's master, and uses only ioctls a master may
already use: atomic commits, `ADDFB2`, `RMFB` and `WAIT_VBLANK` (`drm_ioctl.c:668`). No
kernel code changes, so no new kernel interface and no new threat (R9).

- An event's user data is a fixed tag, never a pointer.
- Event delivery through the node's `select` and `read` is the node's existing path (M2
  note §2). §6 tests it on the card.
- The page framebuffers belong to app_server's open of the node, as the buffer does. They
  go with the mode, and with the file at close.

## 5. What it should give

- **Up to 60 frames a second on screen,** where the blocking flip gave 30.
- **A window that draws every frame is held only now and then,** as on the VM. Each update
  no longer starts in step with the compositor.
- **No tearing.** Nothing is copied to the page being scanned out, as long as each flip
  makes the next vblank. A flip that misses it is waited for, up to app_server's own timeout
  of one frame (`Compositor.cpp:324`). After a timeout, one frame's copy can reach the page
  still on screen.

## 6. Tests

- **`probes/a1-events`, on the card** (RX 9060 XT, hrev60072+2416, 2026-12-14). It opens the
  display node as a second client and waits for vblank events with `select` and `read`, one
  at a time:
  - 120 of 120 events in 1.99 s, a mean gap of 16.67 ms, the longest 16.88 ms, none out of
    order. PASS. The syslog had only the gpu module's "client … freed".
  - Its first version crashed in its own handler: it passed 0 as the event's user data, which
    DRM hands back (`drmWaitVBlank`'s `signal`). That is how an event was first seen to
    arrive. The process was stopped; app_server and the desktop were not affected.
- **The trace** (`a1-trace` branch, RenkuOS dev tree, test build only): app_server with
  counters, one syslog line a second while the compositor draws. §1's numbers come from it.
  On the VM, with the compositor and the timer, it showed 60 frames and 60 updates a second.
- **The new accelerant on the card** (driver tree `c683d16`, the traced app_server, compositor
  on, RX 9060 XT, hrev60072+2416, 2026-12-14, one boot):
  - The syslog: "amdgpu_kms: flips non-blocking, a framebuffer for each page", then "flipping
    between two pages" and "compositor paced by the vertical retrace". No crash, no failed
    flip.
  - Idle: 8 or 9 frames a second as before (§7), each flip now 17 to 117 µs, where it was
    about 16.7 ms.
  - `m6_tear 20`, RADV: 1191 of 1191 frames, 59.5 a second, the longest gap 169.3 ms (the
    run before the change had 170.3 ms; probably the first frames, not checked). The trace,
    once the window was up: 59 to 61 frames, flips and window updates a second, each flip
    25 to 63 µs, **no frame held**. Before the change: 30 frames, 29 of them held.
  - `m6_tear 20`, lavapipe: 1201 of 1201 frames, 60.0 a second, the longest gap 20.9 ms; the
    trace the same, flips 26 to 36 µs, no frame held.
  - The person watching: "the lines scrolled smoothly" (said during the lavapipe run, after
    the RADV one). Before the change they jumped.
  - Temperatures 34, 35 and 54 °C (edge, junction, memory), 8 to 14 W, the fan at 0 RPM.
  - Load: one 960×540 window, 60 frames a second, 20 s each, 15 s apart.
- **Dragging a window and a mode change, same boot, the person at the screen:** "dragging
  wasn't glitchy like before", and Screen preferences changed the resolution (another aspect
  ratio) and back. The syslog: "flipping between two pages" again after each mode set, no
  failed flip in 406 trace lines, no accelerant error. Twice at that time app_server logged
  "Application for user 0 does not support the current server protocol (0)"
  (`src/servers/app/AppServer.cpp:119-123`): some program asked for a desktop without a
  protocol version. Which one is not traced; it has nothing to do with the flips.
- **Installing over a running accelerant crashes app_server.** The first install copied the
  new file over the one app_server had loaded; the loaded code changed under it and
  app_server died in `kms_accelerant_retrace_semaphore`. A test accelerant is installed by
  copying it under another name in the same folder and renaming it into place, then
  rebooting.

## 7. Not verified, or open

- **app_server can't set the display up again after it restarts** without a reboot. After
  the crash above, launch_daemon started it again; it found the connector, then every
  framebuffer failed with "Permission denied" (EACCES), "Failed to set mode", and the screen
  had no signal. Not known yet: which call refuses (likely DRM master, not checked), and
  whether the old accelerant does the same. The syslog is kept with the captures.

- **The desktop composites about 8 frames a second while idle** (the trace, no program
  running). What damages the screen that often is not known yet.
- Whether amdgpu ever misses the next vblank with a fast flip on this card. The trace will
  show it as long waits.
- app_server holding its lock through `PresentRegion` stays as it is. With a flip that
  returns at once, the lock is held only for the copy.

## 8. Next in A1: FIFO pacing from the vblank

The RenkuOS Vulkan back end paces FIFO by a timer at the refresh interval
(`wsi_common_renku.cpp:510-517`), not by the vblank (M6 note §2). Its own note follows
when this part works.
