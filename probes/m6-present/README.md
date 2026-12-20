# M6: presenting into a window

The window half of M6's gate (ARCHITECTURE §10.2): a Vulkan program presents through
`VK_RENKU_surface`, and "it draws correctly when resized, minimized and restored, first with
`RADV_DEBUG=nodma`, then without". The tearing half needs a person watching the screen, and
is not this probe. This is a probe, not part of a driver.

## Where it comes from

`vksurfaceprobe.cpp` is the probe that tested the RenkuOS back end on lavapipe when it was
written: RenkuOS/Wine, `docs/probes/vksurfaceprobe.cpp` at `e900da9`, by the same author as
this project. It is copied unchanged, so a run on a GPU can be compared with the lavapipe runs
recorded there. It keeps that repository's licence, the GNU LGPL 2.1 or later. The Makefile
and this README are this project's.

## What it does

It opens a 200×200 window with a plain `BView`, makes a `VK_RENKU_surface` and a swapchain on
the **first** Vulkan device, and draws with transfer commands only: the image is cleared to
green, and a red buffer is copied into its bottom half. It reads the pixels back from the
screen (`BScreen::GetBitmap`), so colours and orientation are checked. Then:

- FIFO: 60 presents take about a second at the screen's refresh rate;
- while another thread holds the window's lock, a present gives up after about 100 ms, drops
  its frame and succeeds;
- IMMEDIATE: 60 presents are not paced;
- the window is minimized and restored, and the last frame is back with nothing presented;
- the window is resized: a present reports `VK_SUBOPTIMAL_KHR`, the surface reports the new
  size, and a recreated swapchain draws blue over the whole new area;
- the swapchain and surface are destroyed, and the view no longer shows the frame.

It prints PASS or FAIL per check, and exits with the number of failures. The screen must show
the desktop: with the screensaver running every pixel reads `000000`.

## The load

One small window for about six seconds, and about 200 presents of a 200×200 or 300×260 image,
each a clear and a buffer copy. No shaders.

## Building and running

It builds on RenkuOS with `make`, which needs the Vulkan headers and loader packages
(docs/SETUP.md).

It takes the first device the loader lists. To run it on a driver that is not installed, point
the loader at that driver's manifest alone with `VK_DRIVER_FILES`. Over ssh, `LIBRARY_PATH`
starts empty, so give it in full. Run it from a session on the machine's desktop, or over ssh
while the desktop is up: the window opens on the machine's screen.

## presentmodeprobe

`presentmodeprobe.cpp` is this project's own (MIT). It checks that a swapchain changes its
present mode at a present, with no new swapchain (`VK_KHR_swapchain_maintenance1`), which is
what lets vkd3d-proton switch vsync on and off without remaking the swapchain
(`libs/vkd3d/swapchain.c:2290-2299` in vkd3d-proton 3.2):

- `VkSurfacePresentModeCompatibilityKHR` lists FIFO, IMMEDIATE and MAILBOX for each of them,
  the queried mode first, also into a one-entry array;
- a swapchain made with FIFO and allowed {FIFO, IMMEDIATE}: 60 FIFO presents are paced at the
  screen's rate, 60 that ask for IMMEDIATE (`VkSwapchainPresentModeInfoKHR`) are not, 60 FIFO
  ones after them are paced again, and the window shows each run's colour;
- a swapchain made with IMMEDIATE and allowed {IMMEDIATE, FIFO}: unpaced, then paced once its
  presents ask for FIFO.

The load: one 200×200 window for about five seconds, about 300 presents of a cleared image,
no shaders. It is built and run as vksurfaceprobe is (`make presentmodeprobe`).
