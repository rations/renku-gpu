# A2: the mouse pointer on amdgpu's cursor plane

Copyright 2026, rations.

Today app_server draws the pointer into the screen's pixels. Each move rewrites them, and with
the compositor on (A1) the pointer shares the frames with the windows. Linux shows the pointer
on the display engine's cursor plane instead: a move only changes a position register.
This note gives the KMS accelerant that plane, as Linux's legacy cursor calls drive it.

Sources:
- RenkuOS at `c661e7e8` (`renkuos-source`);
- Linux 7.3 (`linux-7.3`);
- libdrm 2.4.134 (`libdrm-2.4.134`).

The card is the RX 9060 XT, whose display engine is DCN 4.0.1. That was read from its start
log (PLAN, step D).

## 1. What app_server offers

- **Four optional hooks** (`headers/os/add-ons/graphics/Accelerant.h:58-62`, types
  `:316-322`):
  - a colour bitmap;
  - a 16×16 BeOS shape;
  - a move;
  - show or hide.
- **app_server asks for them after `B_INIT_ACCELERANT`**
  (`src/servers/app/drawing/interface/local/AccelerantHWInterface.cpp:345`, `:360`,
  `:409-415`).
- **`SetCursor` tries the bitmap first, then the shape** (`:1370-1455`). If the accelerant
  refuses both, it hides the hardware cursor and draws its own.
  - The rotated screen always gets the software cursor (`:1378-1379`).
  - The move hook gets the pointer's position, not the image's corner. intel_extreme takes
    the hot spot off itself (`src/add-ons/accelerants/intel_extreme/cursor.cpp:104-124`).
- **While the hardware cursor is on, nothing draws the pointer in software.**
  - `_DrawCursor` returns at once (`AccelerantHWInterface.cpp:1651-1654`).
  - The cursor's frame is empty (`HWInterface.cpp:1098`).
  - The compositor draws the cursor only through those (`Compositor.cpp:660-674`).
- **Cursor pixels are B_RGBA32 with premultiplied alpha:**
  - the system cursors are premultiplied when they are made (`CursorManager.cpp:454`);
  - the software cursor blends every cursor as premultiplied (`HWInterface.cpp:720`, `:745`).
- **A BeOS 68-byte cursor becomes a B_RGBA32 bitmap too** (`ServerCursor.cpp:61-80`). So the
  bitmap hook covers every cursor, and the shape hook isn't needed.
- **app_server offers the cursor again after a rotation** (`SetRotation`, `AccelerantHWInterface.cpp:747-750`),
  **but not after a mode change.** A cursor the accelerant has taken must therefore stay right
  through any later mode set, DPMS change and flip, without app_server's help.
- **Not one RenkuOS accelerant gives the bitmap hook today.** Only vesa does, behind
  `FAKE_HARDWARE_CURSOR_SUPPORT` (`src/add-ons/accelerants/vesa/hooks.cpp:250-260`). This path
  in app_server has had little use on real hardware.

### 1.1 The dragged bitmap

- While something is dragged, app_server joins the dragged bitmap and the cursor into one
  premultiplied image (`HWInterface.cpp:1120-1290`).
- **Only the software cursor draws it.** With the hardware cursor on, the frame is empty
  (`:1098`), and `AccelerantHWInterface` never gives the joined image to the accelerant.
  - The remote interface overrides `SetDragBitmap` to send it on
    (`interface/remote/RemoteHWInterface.cpp:552-558`); the accelerant interface doesn't.
- So with a hardware cursor, a drag in Tracker would show the pointer with no icon (read, not
  run).

## 2. What Linux offers

### 2.1 The legacy cursor ioctl, unsynced by design

- **`DRM_IOCTL_MODE_CURSOR`** and `CURSOR2` are master-only (`drm_ioctl.c:690`, `:713`).
  - With a universal cursor plane, which amdgpu has, they become an update of that plane
    (`drm_plane.c:1187-1274`, `:1303-1317`).
  - `DRM_MODE_CURSOR_BO` wraps the handle in an ARGB8888 framebuffer whose pitch is the width
    × 4 (`:1196-1203`, `:1216-1222`).
  - `DRM_MODE_CURSOR_MOVE` takes the image's top-left corner on the CRTC (`:1240-1246`).
  - One call can do both.
- **The helper marks such an update as a legacy cursor update**
  (`drm_atomic_helper.c:3441-3442`). Then:
  - **amdgpu tries it as an async update** (`amdgpu_dm.c:6429-6445`, the same in
    `drm_atomic_helper.c:1132-1133`). It commits at once, outside the normal commit path
    (`:2257-2265`).
  - **If that is refused, the commit still doesn't wait for a vblank.** "Legacy cursor ioctls
    are completely unsynced, and userspace relies on that" (`:1897-1901`), and the flip is
    marked done at once (`:2554-2558`).
- **An async update is refused** (`drm_atomic_helper.c:2114-2182`) if:
  - the CRTC needs a modeset;
  - more than one plane changes;
  - the plane has a fence;
  - **the cursor plane's own previous commit isn't done yet.**

  amdgpu's own check takes only the cursor plane, and not in overlay mode
  (`amdgpu_dm_plane.c:1557-1580`).
- **A page flip doesn't hold the cursor up.**
  - amdgpu adds every plane to a commit only when the CRTC's mode, activity or a few other
    settings change (`amdgpu_dm.c:6191-6219`).
  - The z-order pass leaves the cursor out (`:6225-6254`).
  - On DCN 4.0.1 the cursor is always in native mode (`amdgpu_dm_cursor.c:290-307`), so the
    overlay path that adds all planes (`amdgpu_dm.c:6293-6302`) isn't taken.
  - So A1's non-blocking flips, which name only the primary plane, leave the cursor plane's
    commit alone.
- **An atomic commit of the cursor plane wouldn't do.**
  - A plain atomic commit is synced to the vblank: one move a frame, and a blocking caller.
  - An async atomic flip is taken only for an overlay plane (`amdgpu_dm_plane.c:1564-1566`).

### 2.2 The cursor's limits on this card

- **At most 64×64.** DCN 4.0.1 sets `max_cursor_size` to 64 (`dc/resource/dcn401/dcn401_resource.c:2074-2075`).
  - DRM gives the size as `DRM_CAP_CURSOR_WIDTH` and `HEIGHT` (`drm_ioctl.c:285-296`,
    `amdgpu_dm.c:814-815`).
  - It is read from there, not written into the code. Other DCN versions are larger.
- **The framebuffer has to fit the plane** (`amdgpu_dm_cursor.c:44-106`):
  - no larger than the maximum;
  - not cropped;
  - its width equal to its pitch, of 64, 128 or 256 pixels;
  - linear.
- **Pixels are premultiplied ARGB8888** (`amdgpu_dm_plane.c:1681`), the same bytes as
  app_server's B_RGBA32 on little-endian x86.
- **The buffer is pinned in VRAM** while shown (`amdgpu_dm_plane.c:1239-1245`).
- **A dumb buffer fits.** `amdgpu_mode_dumb_create` (`amdgpu_gem.c:1294-1336`) makes it:
  - linear, contiguous and CPU-mappable;
  - with its pitch aligned to 64 pixels at 4 bytes a pixel (`:1264-1289`).

  So a 64-wide buffer has a 256-byte pitch, as the legacy ioctl assumes.
- **The cursor isn't scaled with the primary plane** (`cursor_not_scaled`, `dcn401_resource.c:2077`).
  - A cursor plane that would itself scale is refused on DCN 4.x (`amdgpu_dm.c:6392-6409`).
  - In a scaled mode (the accelerant's 1920×1080 on a 4K monitor, M2 note 8), a 32×32
    pointer would therefore show at half the size of the rest of the screen, unless the
    accelerant scales the image itself.
- **Edges:** a cursor partly off the screen's top or left is clipped through the hot spot
  register; wholly off, it is hidden (`amdgpu_dm_plane.c:1603-1616`).

## 3. The change

### 3.1 The accelerant (driver tree, `accelerant/kms.cpp`)

**At init:**
- read `DRM_CAP_CURSOR_WIDTH` and `HEIGHT`;
- make two dumb buffers of that size and map them;
- the cursor hooks are offered only if this worked, and if the pitch is exactly the width ×
  4.
- One syslog line says which.

**`B_SET_CURSOR_BITMAP`:**
- Refused, and app_server then draws the pointer itself, when:
  - the colour space isn't B_RGBA32;
  - the size is 0;
  - the image, scaled for the current mode, is larger than the plane.
- Otherwise the image is copied into the accelerant (it keeps it for mode changes). It is
  drawn into the buffer that isn't on the screen, and that buffer is shown together with the
  new position, in one `DRM_IOCTL_MODE_CURSOR` (BO and MOVE), when the cursor is visible.
- Two buffers, so the one being scanned out isn't rewritten under the display engine.
- A buffer is written again only two shape changes later. That is no later than one refresh
  after the async update that showed the other buffer (not measured).

**`B_MOVE_CURSOR`:**
- Keeps the pointer's position. While the cursor is visible and the CRTC is on, it sends the
  image's corner on the CRTC: the position mapped through the mode's plane rectangle, less
  the scaled hot spot (MOVE only).
- The hook can't return an error. A refused move leaves the cursor where it was, until the
  next one.

**`B_SHOW_CURSOR`:**
- Visible: the current buffer and position.
- Hidden: handle 0, which turns the plane off (`drm_plane.c:1215-1229`).

**Scaled modes:**
- The image is scaled by the plane's own factor, with bilinear filtering on the premultiplied
  pixels, so it matches the rest of the screen. The hot spot is scaled with it.
- At 1920×1080 on a 4K monitor that is 2: a cursor up to 32×32 fits.

**After a mode set, and after DPMS comes back on:**
- The kept image is drawn again for the new mode, and shown at the kept position.
- If it no longer fits at the mode's factor, it is drawn at the largest factor that fits, so
  the cursor never disappears behind app_server's back (§1).
- While the CRTC is off, nothing is sent; the state is kept.

**Uninit:** hides the cursor, then frees the buffers.

All cursor state is under the accelerant's lock, as the rest of its state is.

### 3.2 app_server (`AccelerantHWInterface`)

- **While a bitmap is dragged, the software cursor shows the pointer and the bitmap.**
  - `SetDragBitmap` turns the hardware cursor off before handing the bitmap to
    `HWInterface`, which then draws both.
  - When the drag ends, the cursor is offered to the accelerant again, as `SetRotation` does.
  - `SetCursor` doesn't use the hardware cursor while a drag is on.
- That is what every drag looks like today, without a hardware cursor.
- Giving the joined image to the accelerant when it fits is left for later. On this card it
  rarely would: a Tracker icon is 32×32, at an offset from the pointer.

## 4. Security

- **No kernel code changes.** The cursor ioctls were reachable before, through the node's plain
  path (`driver/node_commands.c`, `RENKU_DRM_PLAIN`). They are Linux's own code, master-only
  (`drm_ioctl.c:690`, `:713`). The master is app_server, the first opener (M2 note 3).
- **The buffer is a dumb buffer of the master's own.** Its handle belongs to the open node, and
  its mapping is M0's team mapping (not cloneable).
- **Inputs:** every size, position and colour space from app_server is checked before
  anything is written.
  - The copy into the buffer is bounded by the plane's size, and by app_server's
    `bytesPerRow` against the width.
  - Positions are clamped to the 16-bit range DRM takes.
- **A program can't reach any of this.** Programs never call the accelerant: app_server
  does, from its own team. A program only chooses its cursor's pixels through app_server, as
  before.

## 5. Tests

**On the card,** with the person at the screen. Light load: a desktop and the mouse.
- The syslog line at app_server's start.
- **The pointer:**
  - moving, over windows and the desktop;
  - its shape changing, e.g. the I-beam over text and the resize arrows;
  - at the screen's edges and corners.
- **A drag in Tracker:** the icon follows the pointer, and the hardware cursor is back after
  the drop.
- **A mode change, and back.**
- **The screen saver:** blank, then wake.
- **A non-master client's `DRM_IOCTL_MODE_CURSOR`:** EACCES, the failure path (a small probe
  opening the node as a second client, as `a1_events` does).
- **Not tested until A3:** the scaled modes.

### 5.1 Built, and the probe (RX 9060 XT, hrev60072+2416, 2026-12-15)

- **The accelerant:** driver tree `ff658aa`, built on the build VM as `renkuos-build.sh` step 8
  does, with no warnings (`-Wall`).
- **app_server:** RenkuOS `85201697`, on top of A4 `3462e303`. Built with jam, with no warnings.
- **`a2_cursor`, run on the card** while app_server (the A4 build) is the master:
  - it reads a cursor plane of up to 64×64, confirming §2.2 on the hardware;
  - "no flags": refused, Permission denied;
  - "a move": refused, Permission denied;
  - PASS.

### 5.2 On the screen (RX 9060 XT, hrev60072+2416, 2026-12-15)

Installed as §3 says, the accelerant by a rename in its folder, and app_server `85201697`
started at boot. Run once, after one reboot. The person at the screen saw every result
below. The load was a desktop and the mouse.

- **The syslog at app_server's start:** "amdgpu_kms: cursor plane, up to 64x64", and no cursor
  errors. The only warning is A3's known `optc401_disable_crtc` timeout.
- **The pointer:**
  - Its default shape is RenkuOS's hand (`CursorManager.cpp:52`, `:67`).
  - It moves normally over the desktop and windows.
  - It reaches every corner and edge, with no flicker or trail.
- **The shape changes:** StyledEdit's text area gives the I-beam (`TextView.cpp:5003-5015`),
  and the hand comes back outside it. The resize arrows were not looked for on their own.
- **A drag in Tracker:** the icon follows the pointer, and the pointer is normal after the drop.
- **A resolution change in Screen preferences, and back:** the pointer looks and moves normally
  at each mode. The syslog shows both mode sets ("flipping between two pages"), with no
  cursor errors.
  - Between them, app_server logged "Application for user 0 does not support the current
    server protocol (0)" eight times (`AppServer.cpp:115-123`). That means some program sent
    app_server messages of code 0 (`AS_GET_DESKTOP`, `ServerProtocol.h:36`) without the
    version that `AppMisc.cpp:220-223` always adds.
  - Neither A2 nor A4 changes that path. Which program sent them is not known. The message is
    not in the two earlier logs on the card.
- **Not run:** the screen saver's blank and wake.
- **Readings after the tests:** 33 °C edge, 34 °C junction, 54 °C memory, 7 W, fan at 0 RPM.

## 6. Open

- The joined drag image on the hardware cursor (§3.2).
- More than one head. The accelerant drives one (M2 note 8).
