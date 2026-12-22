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
   region being redrawn (`Window.cpp:2283-2294`). So each update begins the moment a flip
   ends, which is also when the compositor builds its next frame (`Compositor.cpp:296-308`).
4. While a window is updating, the compositor keeps what the screen shows in that region,
   for up to 100 ms (`Compositor.cpp:524-547`, `Window.cpp:65`, `:440-448`), so that no
   half-drawn window is seen. A view bitmap set every frame starts a new update every
   frame (`ServerWindow.cpp:2089-2095`). So the window was almost always held.
5. The compositor also waits for the next retrace after the flip has finished
   (`Compositor.cpp:306-308`), so the screen gets at most one frame in two: 30 a second.

Nothing in app_server needs to change for this. Its `PresentRegion` expects a driver's
`MOVE_DISPLAY` to only request the flip, and the retrace wait to separate frames
(`AccelerantHWInterface.cpp:1604-1609`). The other accelerants' `MOVE_DISPLAY` program the
scanout start and return (`intel_extreme/mode.cpp:1155-1173`). Linux compositors flip with
non-blocking commits and wait for the flip's event.

## 3. The change (the accelerant only)

1. **A framebuffer for each page.** app_server asks for a mode twice as high, plus one row,
   for its second page (`AccelerantHWInterface.cpp:627-633`), and flips with
   `MOVE_DISPLAY(0, 0)` and `MOVE_DISPLAY(0, height)` (`:1628`). The accelerant adds two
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

## 8. A1 part 2: FIFO paced by the retrace

### 8.1 Seen, and why

The RenkuOS Vulkan back end paced FIFO by a timer at the refresh interval, computed from the
mode's timing (`wsi_common_renku.cpp:510-517` at the M6 commit `82616fd`, in
`mesa-renku-dev`). A timer is not locked to the retrace. Its phase drifts against it, so now
and then two presents fall into one refresh interval: the compositor shows only the second,
and the first is never seen. In another interval none falls, and the frame before repeats.

### 8.2 What RenkuOS offers a program (`renkuos-source`, `c661e7e8`)

- `BScreen::WaitForRetrace(timeout)` (`headers/os/interface/Screen.h:36-37`). It asks
  app_server once for the retrace semaphore (`src/kits/interface/PrivateScreen.cpp:754-767`,
  `AS_GET_RETRACE_SEMAPHORE`, `src/servers/app/ServerApp.cpp:3468-3480`), then waits on it
  (`PrivateScreen.cpp:268-286`).
- app_server hands out the accelerant's semaphore, or `B_UNSUPPORTED` where the accelerant
  has none (`AccelerantHWInterface.cpp:1180-1196`). The compositor waits on the same one
  (`:1200-1207`).
- The amdgpu accelerant wakes every thread already waiting at each vblank, or once a pending
  flip has landed (driver tree `c683d16`, `accelerant/kms.cpp:776-816`). So a wait ends at the next
  retrace, never at an old one.
- A program may wait on app_server's semaphore. The kernel refuses userland calls only on
  the kernel team's semaphores (`src/system/kernel/sem.cpp:370-375`, `:764-770`).
- A wait with a zero relative timeout returns `B_WOULD_BLOCK` when nothing is released
  (`sem.cpp:773-776`).
- The main screen's `BPrivateScreen` is kept for the program's life
  (`PrivateScreen.cpp:155-169`), so holding a `BScreen` per swapchain costs nothing per frame.

### 8.3 The change (Mesa dev tree, `6963930`, then `7f4283c`)

The first version (`6963930`) waited for the retrace and handed the frame over at once. On
the card that froze the window (§8.6). The compositor builds a frame as soon as damage wakes
it, then waits for the retrace and flips (`src/servers/app/Compositor.cpp:296-308`). So it
takes in new damage right after each retrace, the very moment the program woke. Its window
was in an update in every frame, and the compositor held its old pixels
(`Compositor.cpp:524-547`).

The second version (`7f4283c`) hands frames over **half a refresh after the retrace**, the
furthest point from where the compositor takes them in, on a grid locked to the retrace:

- At swapchain creation, for FIFO only: a `BScreen` for the main screen, and one wait with
  timeout 0. `B_OK`, `B_WOULD_BLOCK` or `B_TIMED_OUT` means the driver has a retrace; any
  other result means the timer paces, as before.
- Each FIFO present, before the bitmap goes to app_server:
  - the next slot is one refresh interval after the last;
  - when the retrace before that slot is still to come, wait for it (at most two
    intervals), and the slot is half an interval after it. That locks the grid again;
  - when that retrace has passed already, wait for the slot by the clock, so a program that
    needs most of an interval keeps the full rate;
  - when the slot has passed (a slow program), hand the frame over at once.
  - A wait that fails (app_server restarted, the semaphore is gone) switches the swapchain
    to the timer. A wait that times out (no retrace, the screen off) goes on.
- MAILBOX and IMMEDIATE are unchanged.
- No app_server, accelerant or kernel change.

### 8.4 Security

A program waits on a semaphore app_server already gives to any client that asks
(`BScreen::WaitForRetrace` is public API). Nothing new is shared and no protection changes.

### 8.5 How it is measured

The trace app_server (`a1-trace` branch, `307afedd`) counts, for each composed frame, how
many window updates ended since the frame before. With one program drawing at the refresh
rate, 2 or more means one of its frames was never shown.

### 8.6 Tests on the card

RX 9060 XT, hrev60072+2416, 2026-12-14, the accelerant from §3, compositor on, the trace
app_server. `m6_tear 20` each time, 15 s apart; the person watching.

- **The trace disturbed what it measured.** Its first form printed with `debug_printf` from
  the compositor's thread once a second. Userland debug output is written to the serial
  port with interrupts off, under the kernel's debug spinlock
  (`src/system/kernel/debug/debug.cpp:1742-1746`, `:1589-1604`), and serial output is on by
  default (`:1805`): about 20 ms a line at 115200 baud. Every run then showed one disturbed
  frame a second. The trace now logs from its own thread through `syslog()` (`a1-trace`
  `04b7f0d2`). syslog_daemon folds identical lines into "Last message repeated", so the
  totals below count those too.
- **Timer against the first retrace version** (busy seconds only):

  | Run | frames | updates | no update | 2+ updates | held | seen by the person |
  |---|---|---|---|---|---|---|
  | RADV, timer (installed) | 1260 | 1260 | 0 | 0 | 0 | scrolled smoothly |
  | RADV, retrace at once | 1317 | 1311 | 17 | 8 | 1267, up to 60 a second, the whole window | moved a little, then stood still |
  | lavapipe, timer (installed) | 1184 | 1186 | 2 | 2 | 1 | scrolled smoothly |
  | lavapipe, retrace at once | 1182 | 1183 | 2 | 1 | 723, up to 40 a second, the whole window | scrolled, jittering |

  So waking on the retrace is wrong here, and the timer was right in these runs only
  because its phase happened to sit away from the retrace. It drifts, and crosses it now
  and then.
- **Half a refresh after the retrace (`7f4283c`)**, the new RADV and lavapipe from a test
  folder, chosen with `VK_DRIVER_FILES`; no reboot. Run twice each; the person watched the
  second pair (they were not on the card's screen for the first):

  | Run | presented | longest gap | frames | updates | no update | 2+ updates | held | seen |
  |---|---|---|---|---|---|---|---|---|
  | RADV, 1st | 1201 of 1201 | 16.8 ms | 1307 | 1309 | 1 | 1 | 0 | not watched |
  | lavapipe, 1st | 1201 of 1201 | 25.4 ms | 1187 | 1183 | 5 | 0 | 0 | not watched |
  | RADV, 2nd | 1201 of 1201 | 16.7 ms | 1306 | 1307 | 2 | 1 | 0 | scrolled smoothly |
  | lavapipe, 2nd | 1201 of 1201 | 17.1 ms | 1195 | 1194 | 3 | 1 | 0 | scrolled smoothly |

  In the first pair, read second by second, every full second had 60 frames and 60 updates
  with no frame held, skipped or repeated. The odd frames all fall in the part seconds when
  the window opens and closes. The timer's RADV runs had a longest gap of about 170 ms at
  the start; this has none. Temperatures 34, 35 and 54 °C, about 8 to 14 W.

### 8.7 Open

- **app_server can freeze a window that draws in step with the retrace.** Any program that
  draws right after `BScreen::WaitForRetrace` ends each update just as the compositor takes
  in damage, and the compositor holds its old pixels frame after frame
  (`Compositor.cpp:524-547`); the 100 ms limit (`Window.cpp:65`) is per update, so it never
  ends the hold. A view bitmap is replaced whole, so holding it is not needed. To raise
  with app_server once A1 is done.
- After a mode change to another refresh rate, a swapchain keeps the interval it was made
  with. It sets the half-interval offset, the "slot has passed" test and the wait limit.
- A program that keeps needing between half and a whole interval waits by the clock only,
  so its grid is not locked again until it is faster for a frame. The clock's interval
  comes from the mode's timing and drifts slowly against the real retrace.

### 8.8 Installed (RX 9060 XT, hrev60072+2416, 2026-12-14)

- **RADV** from `7f4283c`, prepared as in the M10 note §4.3: debug-stripped (`strip
  --strip-debug`), then the build's RPATH removed with meson's depfixer. The RPATH named the
  build machine's libdrm build folders. The installed file is `983650fe`, and has no RPATH or
  RUNPATH.
- **The stage** is the M10 stage with only RADV replaced. `userland-install.sh` remove, copy,
  install, check: twelve paths, and the installed files match the sums.
- **`vulkaninfo --summary` with the normal environment:** GPU0 the RX 9060 XT (RADV), GPU1
  llvmpipe, as before.
- **`m6_tear 20` after a reboot onto the A4 app_server,** with no test settings, so RADV was
  picked by itself. Two runs:
  - first: 1192 of 1192 frames in 20.02 s, 59.6 per second, longest gap 161.0 ms;
  - second: 1201 of 1201 frames in 20.00 s, 60.0 per second, longest gap 16.7 ms.

  The gap counts the first frame (`m6_tear.cpp:358-369`), so the 161 ms is start-up work
  done once after the install. Building shaders for a cold cache is the likely cause, but
  this was not checked; step E's install showed a 144 ms gap at the start too. The person
  saw the first run scroll smoothly. The syslog shows no errors. The card was at
  34/35/55 °C, 9–14 W, the fan at 0 RPM.
- **lavapipe is not replaced.** The system package `mesa_lavapipe` (26.3.1-5) provides it, in
  `/boot/system/add-ons/vulkan/icd.d`. A non-packaged copy would be a second manifest for the
  same driver. Whether the loader would then list llvmpipe twice was not checked. lavapipe
  gets the new pacing with the Mesa package, when the recipe is updated.
- **app_server:** the launch file points at the A4 build again, which has no trace. It takes
  effect at the next boot. The trace stays on its own branch, for later measurements.
