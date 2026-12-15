# a3-modes

Shows each of the screen's modes in turn, for the person at the screen to check (A3 note 3).

- `a3_modes list` prints every mode: its number, size, refresh rate and pixel clock. It marks
  the current mode, and the modes that look scaled (the totals, sync and pixel clock of a
  taller mode; the probe's reading, not the accelerant's).
- `a3_modes cycle [seconds] [first [last]]` covers the screen with a window and sets each
  mode, or the modes `first` to `last` (counted from 1), with `BScreen::SetMode` and
  `makeDefault` false.
  - The window shows a green frame on the outermost pixels, a red mark in each corner, and
    the mode in the middle.
  - The person answers each mode: Space or Enter if it looks right, B if it doesn't, Escape to
    stop.
  - With no answer after `seconds` (default 20), the probe moves on.
  - It then sets the original mode back.
  - It exits 0 when every mode was set and answered as right, and the original mode is back.

Run it from a shell on the machine itself, or over ssh: it opens its window on the screen
either way. Build it on RenkuOS with `make`.
