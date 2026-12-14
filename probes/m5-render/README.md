# M5: an offscreen render, compared with lavapipe

The render half of M5's gate (ARCHITECTURE §10.2): "the image matches a lavapipe reference".
`vulkaninfo` (Vulkan-Tools, SOURCES.md) covers the other half. This is a probe, not part of a
driver.

## What it does

`m5_render render <device> <out.ppm>` runs on the first Vulkan device whose name contains
`<device>`:

- it prints the device and whether it offers `timelineSemaphore`, and refuses one that doesn't;
- it draws `m5.vert`'s picture into a 256×256 `R8G8B8A8_UNORM` image on the graphics queue:
  a 96×96 square in one flat colour, and a triangle with its colour interpolated between
  red, green and blue;
- it copies the image into host-visible memory, waits for a timeline semaphore to reach 1, and
  then for the submission's fence, each for at most 5 s;
- it writes the picture as a PPM.

`m5_render compare <a.ppm> <b.ppm>` reports how many pixels each picture drew, how many differ,
and the largest difference in any channel. It says `MATCH` when no channel differs by more
than 1.

- Every corner is on a whole pixel, so which pixels are covered should match exactly. Both
  pictures draw 20,864 pixels: 9,216 for the square and 11,648 for the triangle.
- The difference of 1 allows rounding in the triangle's interpolated colour. That tolerance is
  this probe's choice, not a rule from elsewhere.

`m5_render list` prints every device the loader finds.

Every command prints the driver's own warnings and errors on stderr, as `vulkan warning:` or
`vulkan error:` lines, through a `VK_EXT_debug_utils` messenger when the loader offers that
extension. Mesa's drivers say where an error came from only that way; the call itself returns
just a `VkResult`, and RADV turns any failure while submitting into `VK_ERROR_DEVICE_LOST`.

## The load

One draw of 9 vertices, and one copy of 256 KiB. Shaders are compiled once. The program runs
in well under a second, apart from the 5 s limit on a wait that never ends.

## Building and running

It builds on RenkuOS with `make`, which needs the Vulkan headers and loader packages and
`glslangValidator` (docs/SETUP.md).

To try a driver without installing it, point the loader at its manifest with
`VK_DRIVER_FILES`. Over ssh, `LIBRARY_PATH` starts empty, so give it in full.
