# G1: a program's memory imported into the GPU

The import probe of M8's tests (`docs/design/M8-frames-from-gpu-memory.md` §6): the path the
RenkuOS WSI uses for each swapchain image, run on its own. This is a probe, not part of a
driver.

## What it does

`g1_import <device>` runs on the first Vulkan device whose name contains `<device>`, which
must offer `VK_EXT_external_memory_host`. It prints the device's
`minImportedHostPointerAlignment`, then:

1. **An import.** It makes a 16-page `B_FULL_LOCK` area, fills it from the CPU, and imports it
   as a buffer's memory (`VkImportMemoryHostPointerInfoEXT`). The GPU fills the buffer
   (`vkCmdFillBuffer`), and the CPU reads every word back through the area.
2. **The area deleted while imported.** The program deletes the area, and the GPU fills the
   buffer again. The kernel's clone still holds the pages (M8 §2.2), so this must neither fail
   nor crash.
3. **Refusals.** Each must fail in `vkAllocateMemory`: heap memory (`B_NO_LOCK`), a read-only
   area, a lazy-lock area, and an area imported a second time while its first import lives
   (M8 §2.2.1: no page is in two holds).

It prints one line per check, and the driver's warnings and errors through a
`VK_EXT_debug_utils` messenger, as `m5_render` does. It exits 0 only if every check passed.

Not covered here: the per-team limit. On a card it is half of VRAM plus GTT, so reaching it
would wire gigabytes. The layer test (test 10) covers it with a limit of two pages.

## The load

Two fills of 64 KiB on one queue, each wait bounded by 5 s. It runs in well under a second.

## Building

On RenkuOS: `make`.
