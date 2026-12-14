# M6: the tearing test

The tearing half of M6's gate (ARCHITECTURE §10.2): "the compositor waits on amdgpu's vblank,
and the tearing test shows none". A person watches the screen; the program can't see a tear
itself. This is a probe, not part of a driver.

## What it does

`m6_tear [seconds]` opens a 960×540 window at the top left of the screen. It shows three white
bars, 24 pixels wide, moving sideways over black, 8 pixels a frame. It presents through
`VK_RENKU_surface` in FIFO mode on the **first** Vulkan device, for 10 seconds unless told
otherwise (1 to 30).

- **What to look for:** a torn frame shows as a bar broken sideways along a horizontal line,
  with its top and bottom parts in different places.
- **Each frame** is a clear and three buffer copies. It uses transfer commands only, with no
  shaders.
- **At the end** it prints the device, how many frames were presented in how long, and the
  longest gap between two presents. It exits with 0 when every frame was presented.

## The load

One window, 60 frames a second at a 60 Hz refresh, for the given time. Each frame is a
960×540 clear and copy on the GPU, then one CPU copy of about 2 MB into the window's bitmap.

## Building and running

It builds on RenkuOS with `make`, which needs the Vulkan headers and loader packages
(docs/SETUP.md). It runs the same way as `../m6-present`, with `VK_DRIVER_FILES` and a full
`LIBRARY_PATH` over ssh, while the desktop is up.
