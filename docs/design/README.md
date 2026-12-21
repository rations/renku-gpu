# Design notes

One note per feature, written before its kernel code (AGENTS.md §9; R9 §8, C15). Each says
what is built, what a hostile program could do with it and how the design stops that, how it
is tested, and what is not verified. Facts are cited as in the research notes
([../research/README.md](../research/README.md)); choices of the design are marked as such.

- [M0](M0-shared-core.md): the shared GPU core, `generic/gpu`: firmware loading, nodes,
  clients, mappings into a team, kernel floating point.
- [M1](M1-amdgpu-bringup.md): the compatibility layer, and amdgpu starting on the
  RX 9060 XT.
- [M2](M2-display-node.md): the display node, the RenkuOS libdrm, the KMS accelerant, and
  the kernel console following the screen.
- [M3](M3-buffers.md): buffers and GPU virtual memory: the render node, CPU mappings
  pinned while mapped, and the limits on pinned memory.
- [M4](M4-submission.md): submission, sync objects and recovery: descriptors for GPU
  objects from the gpu module, a dead program's queue, counts on kernel objects.
- [M5](M5-radv.md): RADV on amdgpu through RenkuOS's libdrm: Mesa's own Linux path, three
  small Mesa changes, vulkaninfo and an offscreen render probe.
- [M6](M6-presenting.md): presenting on the GPU through `VK_RENKU_surface`: the back end
  waits for the frame's copy and reads it from cached memory, and RADV offers the surface.
- [M10](M10-opengl.md): OpenGL on the GPU: RenkuOS's EGL driver creates radeonsi on amdgpu's
  render node through libdrm; no LLVM or libelf; installed like RADV.
- [M8](M8-frames-from-gpu-memory.md): frames from GPU memory: the GPU writes into the
  window's bitmap (user pointers held by a kernel clone), then full-screen scanout through
  PRIME descriptors (Decision 8b), then a GPU compositor proposal. G1 built and run on the
  card.
- [M11](M11-buffer-sharing.md): buffer sharing by descriptor (PRIME): dma-bufs as the gpu
  module's descriptors, a seek hook, the node forwarding PRIME; what a Direct3D 12 game under
  Wine needs at start. Built and run on the card.
- [M12](M12-video.md): video decode and encode: VCN 5.0.0 on (patch 0002 narrowed), RADV's
  Vulkan Video, FFmpeg 9.1 built with Vulkan as the test tool, then the media kit. Built and
  run on the card; the media kit is not done.
- [A1](A1-compositor-flips.md): the compositor's page flips on amdgpu: non-blocking, one
  framebuffer per page, paced by DRM's flip and vblank events.
- [A3](A3-modes-on-screen.md): every mode on the screen, and why the boot's REG_WAIT warning
  is Linux's own.
- [A4](A4-direct-windows.md): app_server refuses direct mode when the screen's buffer can't be
  shared, so `BDirectWindow` programs draw through it instead of being killed.
- [GPU temperatures](gpu-temperatures.md): amdgpu's sensors as read-only
  `/dev/power/amdgpu_thermal` nodes for ActivityMonitor.
