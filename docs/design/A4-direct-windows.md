# A4: app_server refuses direct mode when the screen's buffer can't be shared

Copyright 2026, rations.

The person's choice (2026-12-14, M10 §5): app_server stops offering direct mode when the front
buffer can't be shared, and such programs draw through app_server. The scanout buffer stays
private (M0). The compositor (A1) comes later, on top of this.

Sources: RenkuOS at `c661e7e8` (`renkuos-source`), libglvnd 1.7.0 (`libglvnd-1.7.0`).

## 1. What happens today

- A `BDirectWindow` asks for direct mode when it is made: `_InitData` sends
  `AS_DIRECT_WINDOW_GET_SYNC_DATA` (`src/kits/game/DirectWindow.cpp:590`). app_server answers
  with `_EnableDirectWindowMode()` (`src/servers/app/ServerWindow.cpp:1113-1126`).
- Without the compositor, each connection hands the window the front buffer
  (`ServerWindow.cpp:4569-4572`). `DirectWindowInfo::SetState` takes the buffer's area and
  makes it cloneable (`src/servers/app/DirectWindowInfo.cpp:107-113`). It ignores the result
  of `set_area_protection`.
- The KMS accelerant's front buffer is M0's team mapping, an area marked `B_KERNEL_AREA`. The
  kernel refuses a program's change to such an area with `B_NOT_ALLOWED`
  (`src/system/kernel/vm/vm.cpp:3198-3206`).
- The client's daemon then can't clone it. It returns without releasing the acknowledgement
  (`DirectWindow.cpp:497-503`), and app_server kills the program on the timeout
  (`ServerWindow.cpp:4574-4585`).

## 2. Who uses direct mode, and what refusing it costs

- **OpenGL programs gain nothing from it on RenkuOS.** glvnd's `BGLView::DirectConnected` and
  `EnableDirectMode` are empty (`libglvnd-1.7.0/src/HGL/GLView.cpp:452-460`). GLTeapot
  (`src/apps/glteapot/TeapotWindow.cpp:219-229`) and the OpenGL screen savers (Gravity,
  Flurry, GLife: `src/add-ons/screen_savers/*/`) only forward to them. Gravity draws through
  GL from `Draw()` either way (`gravity/Gravity.cpp:93-96`).
- **The screen saver window** is a `BDirectWindow` (`src/bin/screen_blanker/ScreenSaverWindow.cpp:88`).
  The runner calls `DirectDraw` and then `Draw` for every frame
  (`src/kits/screensaver/ScreenSaverRunner.cpp:223-227`). IFS, the one saver here that
  writes to the screen itself, draws through its view while it has no bits
  (`ifs/IFSSaver.cpp:199-226`).
- **The client handles a refusal already.** When the reply isn't `B_OK`, `_InitData` returns
  before it clones anything or starts the daemon (`DirectWindow.cpp:590-595`). Its cleanup
  only undoes what was started (`:636-660`, with `DW_NEEDS_LOCKING` 0 at `:33`). app_server
  already refuses this way when there is no front buffer, and when the screen is turned
  without the compositor (`ServerWindow.cpp:4714-4730`).
- **Full-screen direct mode** is already not offered. `SupportsWindowMode` asks for
  `B_PARALLEL_ACCESS` in the mode (`DirectWindow.cpp:442-450`), and the KMS accelerant's
  modes have only `B_DPMS` (driver tree `accelerant/kms.cpp:320`).

## 3. The change (RenkuOS/Source, app_server only)

1. **`_EnableDirectWindowMode` refuses with `B_UNSUPPORTED`** when there is no compositor and
   the front buffer can't be shared. Beside the existing two refusals.
2. **How "can't be shared" is known:** the kernel is asked, and nothing is changed. app_server
   cannot rely on seeing `B_KERNEL_AREA`. `get_area_info` strips it for a program that
   isn't root (`vm.cpp:5808-5831`; `B_USER_AREA_FLAGS`,
   `headers/private/system/vm_defs.h:30-31`). So app_server sets the area's own user flags
   back unchanged:
   - A program may pass only `B_USER_PROTECTION | B_CLONEABLE_AREA` (`vm.cpp:5871-5872`), so
     the check masks the value to those flags. The kernel adds back the kernel flags and the
     other area flags before it compares (`:3226-3228`, `fix_protection` at `:4622-4627`).
     *Found by the probe (§5):* passed unmasked, as root gets it, the value was refused with
     `B_BAD_VALUE` for every area, which would have turned direct mode off for every
     driver.
   - `vm_set_area_protection` refuses a kernel area, or another team's area, before it looks
     at the value (`vm.cpp:3198-3225`). An unchanged protection then returns at
     `:3229-3230`.
   - So a refusal means `SetState`'s own call would fail, and success changes nothing.
   - A front buffer at a kernel address (the old case `SetState` keeps,
     `DirectWindowInfo.cpp:114-117`) is left as it is now.
   - The check sits in `DirectWindowInfo`, so `SetState` and app_server use the same rule.
3. **`SetState` checks `set_area_protection`'s result** in both branches. If it fails, it
   returns that error instead of telling the client to clone an area it can't. app_server's
   existing failure path follows (`ServerWindow.cpp:4574-4585`). With item 1 this is not
   reached on the KMS accelerant. It guards a front buffer that changes after a window
   connects, such as after a mode set.

Not changed:
- **The client daemon,** which doesn't acknowledge when the clone fails
  (`DirectWindow.cpp:497-503`). It is libbe's bug. With item 1 it isn't reached here, and
  fixing it is a separate change.
- **The compositor's path** (`ServerWindow.cpp:4544-4557`), which shares the window's own
  buffer and is not affected.

## 4. Security

- **No protection is weakened.** The scanout buffer stays a kernel area that no program can
  clone or remap (M0, R9). A program can no longer reach the screen's memory through direct
  mode on this driver, and it never could.
- **The check changes no area.** It sets an area's own protection back as it is, in
  app_server's own team, the only team that may change it (`vm.cpp:3220-3225`).
- **A program gains nothing new.** It can ask for direct mode as before. The answer is now an
  error the client already handles, where before it was a kill after a timeout.
- **Noise:** a KDEBUG kernel logs each refused attempt (`vm.cpp:3198-3206`), so each direct
  window opened on the KMS accelerant adds one syslog line. This is a choice: no cache, which
  would need locking across window threads, for a few lines.

## 5. Tests

- **Build:** app_server, with the RenkuOS tree's jam, on the VM.
- **The probe `probes/a4-area`** runs the same check as `CanShare()` on three kinds of area.
  For each it prints the answer, and the protection before and after. For a kernel area it
  also makes `SetState()`'s call:
  - an area the program made;
  - a clone of it, as app_server's mapping of a frame buffer is;
  - with an amdgpu render node, a CPU mapping of a GPU buffer, a team mapping of the gpu
    module, like the KMS front buffer.
- **The VM** (QEMU, its framebuffer can be shared): GLTeapot still gets direct mode. This is
  the regression check: nothing changes for drivers whose front buffer is shareable.
- **The card, the person watching, compositor off:**
  - GLTeapot opens, spins, and closes with Close;
  - the screen saver, one OpenGL saver and IFS, starts and wakes to the desktop;
  - the syslog has no "killed for a problem in DirectConnected()" line.

  Load: one small window or the screen saver, about a minute each.
- **Installing app_server on the card, without the system package:** launch_daemon starts it
  from `/system/servers/app_server` (`data/launch/user:1-4`). In user mode it reads
  `~/config/settings/launch` last (`src/servers/launch/LaunchDaemon.cpp:535-537`). A job of
  the same name there amends the existing one, and its `launch` replaces the path
  (`:1694-1728`; `FindStrings` empties the list first, `src/kits/app/Message.cpp:3030`).
  - So a file there, `service x-vnd.Haiku-app_server { launch <test path> }`, starts the
    test build at the next boot. Nothing in the system package changes.
  - The way back is to delete the file and reboot. ssh doesn't depend on app_server.
  - The person approved a test system package for this (2026-12-14). This lighter way was
    found afterwards.

## 6. Not verified, or open

- Whether "Disable user add-ons" also skips `~/config/settings/launch`. Not read. The way
  back over ssh doesn't need it.
- Whether other `BDirectWindow` programs outside RenkuOS's tree (HaikuPorts) need direct
  mode to draw at all. A program that draws only in `DirectConnected` would show nothing
  without the compositor. RenkuOS's own ones are listed in §2.

## 7. Results

- **The change:** RenkuOS dev branch `a4-direct-windows`, `3462e303`, on `c661e7e8`. Three
  files, 56 lines added and 7 removed.
- **Built on the VM** (hrev60072+2416, the tree's gcc 13 toolchain, `jam app_server`): no
  warning in the changed files. app_server is `af2c5339…` (`captures/2026-12-14-a4/build`,
  untracked). The VM tree's three files were checked against the branch.
- **`a4_area` on the VM,** as root, no GPU: own area and clone shareable, protection
  unchanged (0x33, 0x2033). PASS. Its first version passed the protection unmasked and
  failed both, which is how §3's masking was found.
- **`a4_area` on the card** (RX 9060 XT, hrev60072+2416): own area and clone shareable; the
  GPU buffer's mapping (0x6033, a kernel area) not shareable, protection unchanged, and
  `SetState()`'s call refused with `B_NOT_ALLOWED`. PASS. The kernel logged one line for
  each refused call (§4).
- **app_server on the card** (RX 9060 XT, hrev60072+2416, amdgpu KMS, compositor off),
  started from a launch settings file (§5), one boot, the person at the screen
  (2026-12-14):
  - ssh: the running app_server is the test build; the boot's syslog has only the
    warnings every earlier boot has (sshd's pid file, the PS/2 probe, `optc401_disable_crtc`'s
    REG_WAIT);
  - the person: GLTeapot opened, spun and closed with Close; an OpenGL saver and IFS each
    started from Test and woke to the desktop. "It all worked as intended";
  - the syslog after those runs: one line for each direct window opened, the kernel's KDEBUG
    note on `CanShare()`'s unchanged call ("team … tried to set protection 0x33 on kernel
    area … (gpu device memory)", the noise §4 expects). No 0x133 line, which would be
    `SetState()`'s, and no "killed for a problem in DirectConnected()". With the system
    app_server the same runs had logged the 0x133 refusal and "killed … Operation timed out".
    The other new lines, "Cannot open file …/Screen Savers/<name>", are the saver runner
    trying each add-on folder in turn (`src/kits/screensaver/ScreenSaverRunner.cpp:107-124`);
  - this was first read wrongly as "no new line": the syslog had rotated (`syslog.1`) between
    the two readings, and the second read started past the end of the new file;
  - card 40 / 42 / 60 °C (edge, junction, memory), 22 W, fan 0 RPM afterwards
    (`captures/2026-12-14-a4/card-run.txt` and `card-run-syslog.txt`, untracked). PASS.
- **`a4_direct`** (`probes/a4-area`, built on the VM, `d9538736…`), which asks app_server
  for direct mode and waits 3 s for `B_DIRECT_START`:
  - VM, system app_server: granted (the baseline);
  - VM, A4's app_server from a launch settings file, compositor off, after a reboot: granted,
    twice; `SupportsWindowMode()` yes. The regression check of §5 passes
    (`captures/2026-12-14-a4/vm-direct.txt`);
  - card, A4's app_server: refused, `SupportsWindowMode()` no, one KDEBUG line as above,
    card 40 / 43 / 60 °C (`card-direct.txt`). PASS.
- **The VM with GLTeapot,** A4's app_server, the person watching: opened, spun and closed
  normally; the boot's syslog has no kill, no protection line and no debugger call.
- **Kept:** at the person's choice, the card and the VM both keep running A4's app_server from
  their launch settings file until the change is merged (way back: delete
  `~/config/settings/launch/a4-app_server` and reboot).

