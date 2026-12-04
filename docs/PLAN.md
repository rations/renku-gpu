# Plan: hardware Vulkan on RenkuOS

**Status: research.** This plan covers the research that decides the design. The driver work
itself gets its own plan in `docs/ARCHITECTURE.md` once a design is chosen (R7).

## 1. Goal and scope

- **Mesa's own drivers on RenkuOS,** changed as little as possible: NVK for NVIDIA GPUs with
  a GSP (Turing and newer), RADV for AMD GPUs, then Zink for OpenGL on top of them.
- **Presenting through `VK_RENKU_surface`,** as lavapipe does today. Then Wine's Vulkan, DXVK
  and vkd3d-proton work on hardware without changes of their own.
- **Rendering first, display later.** The screen stays on the framebuffer or VESA driver, and
  the WSI copies each finished frame into the window, as it does for lavapipe. Setting display
  modes from the GPU driver is a separate, later step.
- **Two cards to start with:**
  - NVIDIA GeForce RTX 4060: AD107, PCI 10de:2882, Ada;
  - AMD Radeon RX 9060 XT 16 GB: RDNA 4. Its chip, PCI ID and IP versions are to be read
    from Linux's amdgpu tables and confirmed with `listdev` on the card.

  The design should not be limited to these two.

## 2. What exists

Sources are as pinned in [SOURCES.md](SOURCES.md), on 2026-12-03.

- **RenkuOS's Vulkan presentation.** `VK_RENKU_surface` (Khronos extension number 735) is in
  RenkuOSPorts' Vulkan headers, loader and Mesa recipes (SETUP.md has the packages). Its Mesa
  WSI back end uses Mesa's CPU-image swapchain (`wsi_configure_cpu_image`). For a GPU driver,
  that path is already the buffer blit: the GPU renders, then copies into a linear,
  host-visible buffer. So the back end may need no change for NVK and RADV (R1 §5;
  untested, R6).
- **NVK talks to the kernel through Linux's nouveau interface** (`mesa-26.3.1/src/nouveau`):
  `DRM_IOCTL_NOUVEAU_GETPARAM`, the `VM_BIND` and `EXEC` interface
  (`include/drm-uapi/nouveau_drm.h`), sync objects through libdrm (`drmSyncobjCreate`, `Wait`,
  `TimelineWait`), and PRIME handles. R1 makes the full list.
- **RADV talks to the kernel through Linux's amdgpu interface,** through libdrm_amdgpu (to be
  confirmed and listed, R1).
- **RenkuOS's existing GPU work:**
  - **idumych's radeon_hd series**, RenkuOS/Source #739–#749, merged into `main`
    2026-12-01 to 2026-12-03 (R4 §11). A render node,
    `/dev/gpu/radeon_hd/<n>`, beside the display node, with RenkuOS-specific ioctls
    (`headers/private/graphics/radeon_hd/radeon_gpu.h`): buffer objects, per-client GPU
    address spaces, command submission, and fences signalled by interrupt.
    - It covers GFX8 Stoney Ridge (1002:98e4) only.
    - radeonsi runs on it in idumych/mesa-renku, branch `renku/haiku-amdgpu`.
  - **atomozero's PowerVR driver** for the JH7110, #712 and #719 (open; not in `main` at
    2026-12-04), with Mesa's pvr
    Vulkan driver, and Mesa 26.2.8 recipes in #725–#730.
  - **radeon_hd's device table ends at Navi 10** (`radeon_hd/driver.cpp`, the "Navi" block).
    No RDNA 4 entry is listed (to be confirmed, R3).
- **Newest releases:** Linux 7.3, NVIDIA's open-gpu-kernel-modules 620.85.02, Mesa 26.3.1,
  libdrm 2.4.134.

## 3. The decision to research

**The kernel side.** Three ways to drive the GPU:

- **K1. Linux's DRM drivers (amdgpu, nouveau) through a Linux compatibility layer.** This is
  how the BSDs run modern GPUs:
  - FreeBSD runs Linux's drivers on LinuxKPI (`sys/compat/linuxkpi`), packaged as drm-kmod;
  - OpenBSD ports them onto its own, smaller compatibility code in `sys/dev/pci/drm`.

  Both are studied as working examples:
  - which drivers each carries (amdgpu, and whether nouveau is there);
  - how far each runs behind Linux;
  - how much glue each needs;
  - how each handles firmware, memory, fences, dma-buf and interrupts.
- **K2. The vendors' own kernel code.**
  - NVIDIA's open-gpu-kernel-modules (the "RM"), behind a RenkuOS OS-interface layer written
    for this project;
  - for AMD, a native driver in the style of idumych's render node.
- **K3. New native drivers.**
  - For NVIDIA, a client of the GSP firmware, which does most of the GPU's management on
    Turing and newer, written from NVIDIA's own released code: the GSP interface headers in
    open-gpu-kernel-modules (`src/nvidia/inc/kernel/gpu/gsp/`), not nouveau.
  - For AMD, a native bring-up of the card's firmware engines (PSP, SMU, MES and the others
    RDNA 4 needs).

**The userspace side.** Two ways for Mesa's drivers to reach the kernel:

- **U1. The Linux interfaces themselves:** the nouveau and amdgpu ioctls, sync objects and
  PRIME, with libdrm ported. Mesa's drivers then need few changes, and follow new Mesa
  releases easily.
- **U2. RenkuOS's own interfaces,** with a Mesa back end (winsys) per driver. These are
  changes to Mesa that must be carried forward with every release.

**NVIDIA without nouveau (the user's direction, 2026-12-04).** Linux's nouveau is not the
way for NVIDIA. Neither its kernel driver nor its uapi is used; the driver is built from what
NVIDIA has released. That leaves K2 or K3 for NVIDIA, and U2 for NVK:
- **What NVIDIA has released:**
  - open-gpu-kernel-modules is MIT, except when linked into a Linux module
    (`open-gpu-kernel-modules-620.85.02/COPYING:2-26`);
  - it supports the RTX 4060, `2882` (`README.md:928`);
  - its OS-agnostic RM is under `src/`, apart from the Linux layer `kernel-open/`
    (`README.md:155-164`);
  - its client interface is RM alloc, control and free (`NV_ESC_RM_*`,
    `src/nvidia/arch/nvalloc/unix/include/nv_escape.h:33-35`), with the class and control
    headers in `src/common/sdk/nvidia/inc/`;
  - NVK already writes its GPU commands with NVIDIA's class headers
    (`mesa-26.3.1/src/nouveau/headers/nvidia/classes/`, 129 files).
- **The GSP firmware is NVIDIA's binary on every route.** The RM must load the GSP firmware
  of its own release (`README.md:18-20`), from `nvidia/<version>/gsp_ga10x.bin`; Ada uses
  the GA10x file (`kernel-open/nvidia/nv.c:27`, `kernel-open/common/inc/nv-firmware.h:103-108`).
  linux-firmware has only the 535.113.01 and 570.144 GSP builds, which are taken from NVIDIA's
  `.run` (`linux-firmware-20261124/WHENCE:6428`, `:6463`), so 620.85.02's comes from NVIDIA's
  driver package. Its licence is "Redistributable. See LICENCE.nvidia" (`WHENCE:6486-6487`).
- **NVK reaches the kernel only through nouveau.** Mesa 26.3.1's `nvkmd` has a single back
  end, `src/nouveau/vulkan/nvkmd/nouveau` (R1 §2). Without nouveau, NVK needs a new `nvkmd`
  back end, for example over the RM's alloc and control calls. That is U2 for NVIDIA.
- **Nova does the same in Linux** (`linux-7.3/drivers/gpu/nova-core`): it is a GSP client whose
  bindings come from the r570.144 headers (`gsp/fw.rs:5-8`), and it cites OpenRM for hardware
  behaviour (`regs.rs:137`, `falcon/hal/ga102.rs:165`). It is GPL-2.0, so it is useful for
  how-to but not for code.

The two sides are mostly independent: K2 or K3 can still offer U1's interfaces. What is shared
between vendors is part of the question (R5).

**What decides it:**

- what it costs to follow new Linux, Mesa, firmware and NVIDIA releases;
- how much code there is to write, and how much to carry;
- what works soonest on the two cards;
- how well it fits RenkuOS's kernel and its review rules (RenkuOS/Source `AGENTS.md` and
  `contributors.md`: pull request size, splitting a series);
- how it sits beside idumych's and atomozero's work: shared parts, or one interface for all.

Licences are recorded for each source but don't decide anything. One licence fact is checked:
what RenkuOS's contribution rules say about code under other licences in the kernel, since
that shapes how pull requests are made.

## 4. Research tasks

Each task ends in a note in `docs/research/` (see its README), with path:line citations into
the pinned clones.

- **R0. Setup.**
  - Write `tools/local.conf`.
  - Run `tools/fetch-refs.sh --check` and move any pin that has a newer release. Then run
    `tools/fetch-refs.sh`, so every source below is local before anything is read.
  - Check each RenkuOS machine with `tools/graphics-pkgs.sh check`.
  - Sources, all in SOURCES.md:
    - Linux 7.3: DRM, amdgpu, nouveau, Nova, dma-buf, the uapi headers;
    - FreeBSD's LinuxKPI and drm-kmod;
    - OpenBSD's DRM port;
    - NVIDIA's open-gpu-kernel-modules;
    - linux-firmware;
    - libdrm;
    - Mesa;
    - RenkuOS/Source and RenkuOSPorts;
    - idumych's and atomozero's branches.

    Also find out what FreeBSD offers for NVIDIA. If that is only NVIDIA's closed driver, say
    so and clone nothing.
- **R1. What NVK and RADV ask of the kernel.**
  - Every ioctl and libdrm call, with its call sites in Mesa, and what each needs: buffer
    creation and mapping, GPU virtual memory, submission, sync objects (binary and timeline),
    PRIME and dma-buf, device queries, and what is optional.
  - Which of those the WSI path (R6) needs.
- **R2. NVIDIA, the kernel side.**
  - NVIDIA's open RM 620.x: the size of its OS interface layer (`os-interface.h`, about
    170 `os_*` calls), what it needs of the kernel, which parts of `src/` an RTX 4060 needs,
    and whether it builds outside Linux.
  - A GSP client written from the RM's GSP headers (K3): what the boot and the RPC queue
    need, and how much changes between firmware releases.
  - The RM client API (`NV_ESC_RM_*`, the class and control headers) as a target for a new
    NVK `nvkmd` back end.
  - nouveau's GSP code only as a size and scope comparison, not as a reference.
  - Nova: what it does today, and where it is going.
  - How FreeBSD and OpenBSD run NVIDIA GPUs, if at all.
  - The AD107's firmware files in linux-firmware (GSP and the others), and which versions
    nouveau and the RM each need.
- **R3. AMD, the kernel side.**
  - amdgpu for the RX 9060 XT:
    - its IP versions;
    - the firmware it loads, and the order it starts the blocks in;
    - which Linux and Mesa releases first supported it.
  - amdgpu on FreeBSD: which Linux version drm-kmod's newest tag carries, how big LinuxKPI is,
    and whether it already supports RDNA 4.
  - amdgpu on OpenBSD: the same questions, for its own compatibility code.
  - idumych's design: what it covers, and how far it could be taken to RDNA 4.
- **R4. What RenkuOS's kernel offers.** Cite RenkuOS/Source for each:
  - PCI, MSI and MSI-X, and large BARs (resizable BAR);
  - physical memory and contiguous allocation, and IOMMU, if any;
  - mapping buffers into a team, and sharing them between teams (areas, cloning);
  - cleanup when a team dies;
  - waits, timers, condition variables, interrupt handlers and deferred work;
  - loading firmware files;
  - publishing devices and their names;
  - the existing graphics driver and accelerant interfaces, and what app_server expects.
- **R5. A shared core.** What every GPU driver needs, and could share:
  - buffer objects;
  - GPU virtual memory;
  - sync objects and fences;
  - sharing buffers with the WSI and app_server;
  - firmware loading;
  - a device node per GPU.

  Which of these idumych's and atomozero's interfaces already cover, and how they differ.
- **R6. Presenting.**
  - NVK and RADV through Mesa's buffer-blit path into `VK_RENKU_surface`: what changes in the
    RenkuOS back end, cited from RenkuOSPorts' Mesa patches applied to 26.3.1.
  - Zero-copy presentation into app_server, as a later step.
- **R7. `docs/ARCHITECTURE.md`.**
  - The recommended design, with the evidence for and against each option in §3.
  - **The decision is made by a person,** not by the agent.
  - Then the bring-up plan: milestones, each with a probe and a gate.

### Progress

- **R0: done 2026-12-04.**
  - Pins checked; four branch pins moved. All 16 sources are cloned; the 15 cloned this
    session take 3.0 GB.
  - Sources added: FreeBSD ports, for what FreeBSD offers for NVIDIA; RenkuOS/PlanAndGovernance,
    for the licence rule.
  - **FreeBSD and NVIDIA:** drm-kmod builds no nouveau. Its modules are `dmabuf ttm drm
    dummygfx i915 amd radeon linuxkpi_video` (`drm-kmod-6.14/Makefile:6`). FreeBSD's NVIDIA
    support is NVIDIA's own FreeBSD driver: the "official NVidia binary drivers"
    (`freebsd-ports/x11/nvidia-kmod/pkg-descr:1`), version 620.85.02
    (`x11/nvidia-driver/Makefile.version:4`), plus a port of Linux's `nvidia-drm.ko`
    (`graphics/nvidia-drm-kmod/pkg-descr:1`). No NVIDIA driver code was cloned.
  - **drm-kmod:** FreeBSD ports ship drm-kmod tag `drm_v6.12.85_3` as
    `drm-latest-kmod` (`graphics/drm-latest-kmod/Makefile.version:4-5`), not `drm_v6.14`.
    That is for R3.
  - **The AMD test machine** has the graphics packages (SETUP.md, *Installing them on a
    machine with RenkuOS's Mesa 22*).
- **R1: written** ([research/R1-nvk-radv-kernel-interface.md](research/R1-nvk-radv-kernel-interface.md)).
- **R4: written** ([research/R4-renkuos-kernel.md](research/R4-renkuos-kernel.md)).
- **R3: started.** The card's identity is in
  [research/R3-amdgpu-rdna4.md](research/R3-amdgpu-rdna4.md) §1; its IP versions are still
  to be read on hardware.

## 5. Milestones after the decision (tentative)

AMD first: its test machine can stay up and reachable while the work machine runs.

| | Milestone | Gate |
|---|---|---|
| M1 | The driver attaches to the card, maps its registers and loads its firmware | the syslog shows each firmware block started; three boots |
| M2 | Buffer objects and GPU virtual memory | a probe allocates, maps, writes and reads back; a killed client's memory is freed |
| M3 | Submission and fences | a probe's commands run and its fence signals; a hung submission is recovered |
| M4 | RADV: `vulkaninfo`, then an offscreen render | `vulkaninfo` lists the card; the image matches a lavapipe reference |
| M5 | Presenting through `VK_RENKU_surface` | a Vulkan window draws correctly, resized, minimized and restored |
| M6 | M1–M5 for NVK on the RTX 4060 | the same gates |
| M7 | Zink | an OpenGL program renders through Zink on each card |
| M8 | Wine, DXVK and vkd3d-proton on hardware | their probes pass, as on lavapipe |

Each gate is run three times and reported as run or not run, with the RenkuOS build and the
card.

## 6. Test machines

- **RenkuOS on a disk of its own,** in the NVIDIA machine or the AMD machine. Reached over ssh
  (`RENKU_TEST_HOST` in `tools/local.conf`).
- **Builds and research on a RenkuOS virtual machine** (`RENKU_BUILD_HOST`). A VM can't test a
  driver unless a GPU is passed through to it.
- **A GPU passed through to a VM** would let a crashing driver take down only the VM. That is
  unverified for these cards, in particular whether they reset cleanly.
- **Drivers under test are non-packaged add-ons,** and the other disks are never touched
  (AGENTS.md §6, SETUP.md).
- **The AMD test machine is ready first** (2026-12-03): RenkuOS on its own disk, reached over
  ssh as `RENKU_AMD_HOST`, beside another OS that boots RenkuOS once on request
  (`RENKU_AMD_OTHER_OS`, SETUP.md). It has the graphics packages since 2026-12-04, and its
  card is recorded in R3 §1 (1002:7590, revision c0). The NVIDIA machine follows.
