# A3: every mode on the screen, and the boot's REG_WAIT warning

Copyright 2026, rations.

Phase 5 set 1920×1080 and 3840×2160 on the card's 4K monitor and kept them (PLAN, phase 5).
It left two things open:
- the other listed modes were not each tried, nor were the scaled modes (M2 note 8);
- amdgpu prints a `REG_WAIT timeout … optc401_disable_crtc` warning twice every boot.

This note settles both. Neither needs a change to the driver, the accelerant or app_server.

Sources:
- RenkuOS at `c661e7e8` (`renkuos-source`);
- Linux 7.3 (`linux-7.3`).

## 1. The REG_WAIT warning is Linux's own on this card

- **Where it comes from.** `optc401_disable_crtc` turns the timing generator off, then waits
  for it to stop (`drivers/gpu/drm/amd/display/dc/optc/dcn401/dcn401_optc.c:201-235`):
  - first, up to 150 ms in steps of 10 µs, for `OTG_CURRENT_MASTER_EN_STATE` to be 0
    (`:224-227`);
  - then, up to 150 ms in steps of 1 µs, for `OTG_BUSY` to be 0 (`:229-232`). That is the
    wait that times out: "1us * 150000 tries … line:230".
  - The function returns true either way (`:234`).
- **What a timeout does.** `generic_reg_wait` logs the warning and calls
  `BREAK_TO_DEBUGGER()` (`dc/dc_helper.c:316-320`). That is a debug print plus
  `dc_breakpoint()` (`dc/os_types.h:91-95`), which does nothing unless
  `CONFIG_DEBUG_KERNEL_DC` is set (`:75-79`). The port leaves it off, as Linux's build does
  (`config/port-config.tsv:18` in the driver tree). So the only cost is the 150 ms wait.
- **When it comes.** Once while amdgpu takes the outputs over from the firmware, and once at
  the first mode set, when the accelerant's first commit turns the firmware's timing off
  (syslog, every boot since phase 5).
- **Linux does the same on this card.** Linux's own log on the same card has the same two
  warnings (a capture of its dmesg, untracked):
  - while the display core starts, before fbcon;
  - at fbcon's first mode set.

  The line number there is 235, because that kernel is a different version.
- **Decision:** no change. The port runs Linux's code unchanged, with Linux's result. Imported
  code keeps its checks (AGENTS.md §9), and nothing here asks for one to be loosened.
- **Not checked:** whether a Linux newer than 7.3 changes this wait.

## 2. Every mode on the screen

**The modes** are the accelerant's list (`accelerant/kms.cpp`, `build_mode_list`):
- the connector's own modes, from EDID, without interlaced, double-scan and 3D modes;
- the **scaled modes**: each size from amdgpu's common list
  (`amdgpu_dm_connector.c:2820-2836`) that is smaller than the native mode and missing from
  EDID.
  - A scaled mode is the native timing with the smaller size (`kms.cpp:469-475`).
  - The plane scales the picture into the largest centred rectangle of the same shape
    (`fit()`). The monitor sees only its native timing.

**What the person checks for each mode:**
- a picture;
- all four edges of the picture visible, none cut off;
- for a scaled mode: a centred picture, with black bars where its shape differs from the
  monitor's;
- the pointer works.

## 3. The probe, `probes/a3-modes`

`a3_modes` goes through the modes with the public calls that Screen preferences uses:
- `BScreen::GetModeList`, `GetMode`;
- `SetMode` with `makeDefault` false.

A temporary mode only changes the workspace's current configuration. The stored one is
written only with `makeDefault` (`Desktop.cpp`, `Desktop::SetScreenMode`), so the person's
saved mode is never touched.

- **`a3_modes list`** prints each mode with its refresh rate and pixel clock, and marks the
  current one.
  - It also marks the modes that look scaled: the same totals, sync and pixel clock as a
    taller listed mode. That is how the accelerant builds them; it is the probe's reading,
    not something the accelerant reports. A narrower mode of the same height isn't
    taken as scaled: 3840×2160 and 4096×2160 share one timing at 24 Hz.
- **`a3_modes cycle [seconds] [first [last]]`:**
  - It opens a borderless window over the whole screen, which follows each mode change
    (`BWindow::ScreenChanged`). The window has:
    - a bright frame on the outermost pixels;
    - a mark in each corner;
    - the mode written large in the middle: its number, size, refresh, and "scaled" where
      it looks scaled.
  - The person answers each mode with a key:
    - Space or Enter: right;
    - B: wrong;
    - Escape: stop.
  - With no answer after `seconds` (default 20), it moves on and logs "no answer". A black
    screen still ends.
  - Every answer goes to standard output, so the run is read over ssh.
  - At the end, or on Escape, it sets the original mode back.
  - If the probe is killed partway, the saved mode comes back with the next boot.

## 4. Security

- **No new interface.** Every program on RenkuOS may already set the screen's mode through
  app_server (`BScreen::SetMode`); Screen preferences is such a program. The probe uses
  nothing else.
- **No driver, accelerant or app_server change.** The modes it sets are the accelerant's
  own list. `SET_DISPLAY_MODE` accepts nothing else (M2 note 8), so the monitor only gets
  timings it offered.

## 5. Tests

**On the card,** with the person at the screen. The load is light: a mode set every few
seconds, and an idle desktop.
- `a3_modes list`, recorded.
- `a3_modes cycle`, all of them, with the person's answers.
- The syslog after the run, and the temperatures.
- **Not tested:** the screen saver with a scaled mode.

### 5.1 On the screen (RX 9060 XT, hrev60072+2416, 2026-12-15)

The person at the screen saw and answered every mode, once.
- **The probe:** `a3_modes` from `989506a`, built on the build VM, with the card's driver,
  accelerant and app_server from A2.
- **The list:** 39 modes. Modes 1-35 come from EDID:
  - 3840×2160 and 4096×2160 at 60 to 24 Hz;
  - 1920×1080 at 60 to 24 Hz;
  - 1280×1024, 1440×900, 1280×720, 1024×768, 800×600, 720×576, 720×480 and 640×480.

  Modes 36-39 are scaled: 1280×800, 1680×1050, 1600×1200 and 1920×1200.
- **Key check first:** one step on the current mode (1920×1080, 60 Hz). Space was answered as
  "right", and the mode was put back.
- **All 39 were set, and each was the screen's mode afterwards.**
  - Each set took 180-455 ms when the monitor's timing changed.
  - The scaled modes took 20-25 ms, since the monitor's timing stays the same.
  - The original mode was back at the end.
- **24 right:**
  - 3840×2160 at every rate;
  - 1920×1080 at every rate;
  - 1280×1024, 1024×768, 800×600 and 640×480 (both rates);
  - the four scaled modes, centred.
- **15 wrong, all in one way: the picture a little too big.** The green line on the
  outermost pixels was past the screen's edge, and half or more of each red corner showed.
  - The modes: 4096×2160 at every rate, 1440×900, 1280×720 at every rate, 720×576, and
    720×480 at both rates.
  - Every one was set and confirmed as the screen's mode, and the probe draws on the
    outermost pixels. So the card sends the whole picture, and the monitor enlarges it
    (overscan).
  - amdgpu's AVI InfoFrame asks every sink for underscan and IT content, whatever the mode
    (`dc/core/dc_resource.c:4940-4943`, `:4996-5016`). This is Linux's code, unchanged.
  - Most of these are video formats (1280×720, 720×576, 720×480). 4096×2160 is wider
    than the 3840-pixel panel, so the monitor has to crop or shrink it anyway. 1440×900 does
    not fit either pattern.
  - **Decision:** no change, recommended to the person, who asked whether a fix is needed. The modes come from
    the monitor's EDID and Linux lists them too. Hiding them would be a guess.
  - **Not verified:** whether this monitor overscans the same modes under Linux, and
    whether it is on HDMI or DisplayPort.
- **The syslog:**
  - every mode set is logged ("flipping between two pages"), with no driver errors;
  - each mode set also logs app_server's "server protocol (0)" line (A2 note 5.2). So the
    sender is something that reacts to a mode change; it is not identified.
- **Readings after the run:** 34 °C edge, 35 °C junction, 55 °C memory, 8 W, fan at 0 RPM.
- Logs: `captures/2026-12-15-a3/` (untracked).

## 6. Open

- The sender of the "server protocol (0)" messages at each mode change.
- Whether a Linux newer than 7.3 changes the `optc401_disable_crtc` wait (section 1).
