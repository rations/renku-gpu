# Reference sources

Every source this project reads or cites, pinned. `tools/fetch-refs.sh` reads the table
between the markers below and clones each source into `$REFS_DIR/<dir>`. AGENTS.md §2 has the
rules.

Columns, separated by spaces:

- `name`: a short name, used by `tools/fetch-refs.sh <name>`.
- `dir`: the clone's directory under `REFS_DIR`. Versioned (`<project>-<version>`) when pinned
  to a release. Unversioned when pinned to a commit on a branch, whose clone moves with the
  pin.
- `url`: where it is cloned from.
- `pin`: a release tag, or a full commit hash.
- `follow`: how `--check` finds something newer. Either `tags:<regex>` (the newest tag
  matching it) or `branch:<name>` (that branch's head).
- `sparse`: the directories checked out, separated by commas, or `-` for all. Widen one with
  `git -C <dir> sparse-checkout add <path>`.

Clones are shallow (one commit). Before using history (`git log`, `git blame`, a diff against
another version), run `git -C <dir> fetch --unshallow`.

<!-- sources:begin -->
```text
# name            dir                          url                                                     pin                                       follow                                   sparse
linux             linux-7.3                    https://github.com/torvalds/linux                       v7.3                                      tags:^v[0-9]+\.[0-9]+$                   drivers/gpu,drivers/dma-buf,include/uapi/drm,include/uapi/linux,include/drm,include/linux,rust/kernel,Documentation/gpu,drivers/video,arch/x86/configs,Documentation/driver-api,Documentation/arch/x86,drivers/iommu,drivers/base,drivers/pci,drivers/i2c,arch/x86/kernel/fpu,arch/x86/include,include/asm-generic,kernel/locking,Documentation/locking,init,lib,scripts,include/vdso,include/uapi/asm-generic,kernel/module,kernel/printk,mm,Documentation/core-api,kernel/dma,arch/x86/mm,kernel/time,kernel/sched,include/trace/events,kernel/rcu,Documentation/RCU,include/acpi,drivers/acpi,arch/x86/lib,kernel/irq,arch/x86/pci,drivers/firmware,drivers/power/supply,arch/x86/coco,include/xen,arch/x86/kernel/cpu,drivers/hwmon,fs
nvidia-ogkm       open-gpu-kernel-modules-620.85.02 https://github.com/NVIDIA/open-gpu-kernel-modules  620.85.02                                 tags:^[0-9]+\.[0-9]+(\.[0-9]+)?$          -
nvidia-ogkm-570   open-gpu-kernel-modules-570.144 https://github.com/NVIDIA/open-gpu-kernel-modules    570.144                                   tags:^570\.144$                          -
linux-firmware    linux-firmware-20261124      https://gitlab.com/kernel-firmware/linux-firmware.git   20261124                                  tags:^[0-9]{8}$                          nvidia,amdgpu,LICENSES
libdrm            libdrm-2.4.134               https://gitlab.freedesktop.org/mesa/drm.git             libdrm-2.4.134                            tags:^libdrm-[0-9.]+$                    -
mesa              mesa-26.3.1                  https://gitlab.freedesktop.org/mesa/mesa.git            mesa-26.3.1                               tags:^mesa-[0-9]+\.[0-9]+\.[0-9]+$       -
mesa-26.3.2       mesa-26.3.2                  https://gitlab.freedesktop.org/mesa/mesa.git            mesa-26.3.2                               tags:^mesa-[0-9]+\.[0-9]+\.[0-9]+$       -
libglvnd          libglvnd-1.7.0               https://gitlab.freedesktop.org/glvnd/libglvnd.git       v1.7.0                                    tags:^v[0-9]+\.[0-9]+\.[0-9]+$          -
freebsd           freebsd-src-15.1.0           https://github.com/freebsd/freebsd-src                  release/15.1.0                            tags:^release/[0-9]+\.[0-9]+\.0$         sys/compat/linuxkpi,sys/dev/pci,sys/vm
drm-kmod          drm-kmod-6.14                https://github.com/freebsd/drm-kmod                     drm_v6.14                                 tags:^drm_v[0-9]+\.[0-9]+(\.[0-9]+)?(_[0-9]+)?$ -
freebsd-ports     freebsd-ports                https://github.com/freebsd/freebsd-ports                ca1058b65f7a56a97d8366e5e5222c920efe121e  branch:main                              x11/nvidia-driver,x11/nvidia-kmod,graphics/nvidia-drm-kmod,graphics/drm-kmod,graphics/drm-latest-kmod,graphics/drm-612-kmod,graphics/gpu-firmware-amd-kmod
openbsd           openbsd-src                  https://github.com/openbsd/src                          230707077ab002dbbf4b4ad17316a9e9a2f05d8c  branch:master                            sys/dev/pci/drm,sys/kern,sys/sys
renkuos           renkuos-source               https://github.com/RenkuOS/Source                       5e6e94a9e7450235c7326606229553d9972a0163  branch:main                              headers,src/system,src/add-ons,src/servers/app,src/kits/interface,src/kits/app,src/tests/add-ons,build/jam,docs,src/kits/game,build/config_headers,src/libs/compat,src/bin/listdev,src/apps/activitymonitor,src/libs/posix_error_mapper,src/apps/glteapot,src/kits/screensaver,src/bin/screen_blanker,src/preferences/screensaver,src/servers/launch
renkuos-gov       renkuos-planandgovernance    https://github.com/RenkuOS/PlanAndGovernance            9ed3893ac76274e3c1b63c8a9909dfd96ebb84e9  branch:main                              -
renkuosports      renkuosports                 https://github.com/RenkuOS/RenkuOSPorts                 e4b0339ed49a09023f5eead313c8417311f51ac8  branch:main                              sys-libs/mesa,sys-libs/libglvnd,media-libs/vulkan-loader,dev-util/vulkan-headers,renkuos,media-video/ffmpeg,media-video/mpv,media-libs/libplacebo
idumych-radeon    idumych-radeon-gfx8          https://github.com/idumych/Source                       f19d32dac7f264baf7d54984a16b63d6b7af9297  branch:radeon-gfx8/11-query-info         src/add-ons/kernel/drivers/graphics/radeon_hd,src/add-ons/accelerants/radeon_hd,headers/private/graphics,src/tests/add-ons/accelerants/radeon_hd
idumych-mesa      idumych-mesa-renku           https://github.com/idumych/mesa-renku                   c94b1047824e494fc665f688f46d3fffa2824d3e  branch:renku/haiku-amdgpu                -
atomozero-pvr     atomozero-powervr            https://github.com/atomozero/Source                     1d19807f8df1dc5e30ff5fb009f2a6b81755c018  branch:gpu/powervr-render                src/add-ons/kernel/drivers/gpu,headers/private/drivers,src/tests/add-ons/kernel/drivers
atomozero-mesa    atomozero-mesa-recipes       https://github.com/atomozero/Source                     cfc30217122ed90734231559186a26921ecc003a  branch:pr/recipe-mesa-gl-direct          3rdparty/haikuports
vulkan-tools      Vulkan-Tools-1.4.369         https://github.com/KhronosGroup/Vulkan-Tools            v1.4.369                                  tags:^v[0-9]+\.[0-9]+\.[0-9]+$          -
vulkan-docs       Vulkan-Docs-1.4.369          https://github.com/KhronosGroup/Vulkan-Docs             v1.4.369                                  tags:^v[0-9]+\.[0-9]+\.[0-9]+$          chapters,appendices
dxvk              dxvk-v3.2                    https://github.com/doitsujin/dxvk                       v3.2                                      tags:^v[0-9]+\.[0-9]+(\.[0-9]+)?$       -
vkd3d-proton      vkd3d-proton-3.1             https://github.com/HansKristian-Work/vkd3d-proton       v3.1                                      tags:^v[0-9]+\.[0-9]+(\.[0-9]+)?$       -
vkd3d-proton-3.2  vkd3d-proton-3.2             https://github.com/HansKristian-Work/vkd3d-proton       v3.2                                      tags:^v[0-9]+\.[0-9]+(\.[0-9]+)?$       -
dxil-spirv        dxil-spirv-7ce4a2d           https://github.com/HansKristian-Work/dxil-spirv         7ce4a2d2aae92fd4a078c10a59178bafa0668af0  -                                        -
ffmpeg            FFmpeg-9.1                   https://github.com/FFmpeg/FFmpeg                        n9.1                                      tags:^n[0-9]+\.[0-9]+(\.[0-9]+)?$        libavcodec,libavutil,libavformat,libavfilter,libavdevice,libswscale,libswresample,fftools,doc
ffmpeg-8          FFmpeg-8.1.3                 https://github.com/FFmpeg/FFmpeg                        n8.1.3                                    tags:^n8\.1\.[0-9]+$                     libavcodec,libavutil,libavformat,libavfilter,fftools,doc
ffmpeg-6          FFmpeg-6.1.6                 https://github.com/FFmpeg/FFmpeg                        n6.1.6                                    tags:^n6\.1\.[0-9]+$                     libavcodec,libavutil,libavformat,libavfilter,fftools,doc
proton            proton-11.0-3                https://github.com/ValveSoftware/Proton                 proton-11.0-3                             tags:^proton-[0-9]+\.[0-9]+-[0-9]+[a-z]?$ -
proton-wine       proton-wine-11.0-3           https://github.com/ValveSoftware/wine                   proton-wine-11.0-3                        tags:^proton-wine-[0-9]+\.[0-9]+-[0-9]+[a-z]?$ -
```
<!-- sources:end -->

## Why each is pinned where it is (checked 2026-12-03; branch pins moved 2026-12-04)

- **linux v7.3:** the newest release. It holds amdgpu and nouveau under `drivers/gpu/drm`,
  Nova under `drivers/gpu/nova-core` and `drivers/gpu/drm/nova`, Nova's Rust bindings under
  `rust/kernel`, dma-buf, and the uapi headers that Mesa's drivers are written against.
  Added to its checkout on 2026-12-04: `include/uapi/linux`, for `dma-buf.h` (R1);
  `Documentation/gpu/nova`, for what Nova is meant to become (R2); and
  `Documentation/gpu/amdgpu`, for its table of AMD cards' IP versions (R3).
- **open-gpu-kernel-modules 620.85.02:** NVIDIA's newest release.
- **open-gpu-kernel-modules 570.144:** an older release, kept on purpose to measure how much
  the RM's OS interface and client interface change between releases (R2). 570.144 is the
  release of linux-firmware's newest GSP image and of Nova's bindings. Its `follow` matches
  only this tag, so `--check` doesn't report the newer 570.x releases.
- **linux-firmware 20261124:** the newest release. Only `nvidia`, `amdgpu` and `LICENSES`
  (their licence texts, for R2 and R3) are checked out.
  Narrow them further once the files a card needs are known.
- **libdrm 2.4.134:** the newest release.
- **Vulkan-Tools 1.4.369:** for `vulkaninfo`, which RenkuOS has no package of (M5). Pinned
  to the version of RenkuOSPorts' Vulkan headers and loader (1.4.369), since vulkaninfo is
  generated against its headers' version; 1.4.371 was the newest on 2026-12-14.
- **Vulkan-Docs 1.4.369:** the specification's text, for the rules a driver and the WSI must
  keep (G: host memory import). Pinned to the version of RenkuOSPorts' Vulkan headers and
  loader (1.4.369), like Vulkan-Tools. Only `chapters` and `appendices` are checked out
  (sparse paths are folders; the top-level licence files come with any checkout). Added 2026-12-15.
- **libglvnd 1.7.0:** the version RenkuOSPorts' recipe builds (`sys-libs/libglvnd`), with its
  two patches; 1.7.1 is out (2026-12-14). Added 2026-12-14 for how BGLView reaches EGL and how
  EGL vendors are found on RenkuOS (M10).
- **mesa 26.3.1:** the newest release, and the version RenkuOSPorts' Mesa recipe builds. If
  RDNA 4 or NVK needs something newer, add a `mesa-main` entry pinned to a commit, with the
  reason.
- **FreeBSD release/15.1.0:** the newest release tag. The `releng/15.2` branch exists, but 15.2
  has no release tag yet. If drm-kmod's newest tag needs 15.2 or CURRENT, pin that commit
  instead and say why.
- **drm-kmod drm_v6.14:** the newest tag. Its `master` branch may be newer, and its `6.12-lts`
  branch is the long-term one. Which Linux version each corresponds to is part of research
  task R3.
- **FreeBSD ports:** only to cite what FreeBSD offers for NVIDIA GPUs (R0, R2) and AMD GPUs
  (R3): the NVIDIA driver ports, the drm-kmod ports and the AMD firmware port, Makefiles only.
  `graphics/drm-612-kmod` and `graphics/gpu-firmware-amd-kmod` were added on 2026-12-04. The ports tree's release tags stop at
  9.3.0, so it is pinned to `main`. No NVIDIA driver code is cloned.
- **Linux:** `drivers/video` and `arch/x86/configs` were added to the sparse checkout on
  2026-12-04, for probe P1 (R3 §8): the HDMI, aperture and backlight code amdgpu calls, and
  the x86_64 defconfig the builds started from. The builds themselves ran in a full clone of
  the same tag (`v7.3`, c03c1a145) outside the reference directory, since a sparse blobless
  clone can't build.
  `Documentation/gpu` (whole, in place of its `nova` and `amdgpu` folders), `Documentation/driver-api`,
  `Documentation/arch/x86` and `drivers/iommu` were added on 2026-12-04, for the security
  model (R9): DRM's node, master and reset rules, the dma-buf and IOMMU documents, and the
  firmware-signing descriptions.
  `drivers/base/firmware_loader`, `arch/x86/kernel/fpu` and `arch/x86/include/asm/fpu`
  were added on 2026-12-04, for M0's design (M0 note): `request_firmware`'s name check and
  search path, and `kernel_fpu_begin`'s control-register reset.
  `arch/x86/include` (whole, in place of its `asm/fpu` folder), `include/asm-generic`,
  `kernel/locking`, `Documentation/locking` and `init` were added on 2026-12-04, for M1's
  layer (M1 note, 3.6 and 3.7): the x86 and generic headers the layer takes or replaces, the
  rules for Linux's locks and `ww_mutex`, and `init/Kconfig`'s toolchain options.
  `lib`, `scripts`, `include/vdso` and `include/uapi/asm-generic` were added on 2026-12-05,
  for M1's layer (M1 note, 3.8): `lib/refcount.c`, which the port takes, the warnings Linux
  makes errors (`scripts/Makefile.warn`), and the limit, bit and parameter headers the
  layer takes.
  `kernel/module` and `kernel/printk` were added on 2026-12-05, for M1's layer (M1 note,
  3.10 and 3.11): the sections Linux's module loader processes, which the port's build
  refuses, and how Linux's `printk` reads a message's level.
  `mm` and `Documentation/core-api` were added on 2026-12-05, for M1's memory design (M1
  note, 3.13): `kvmalloc`'s and `vfree`'s rules, and `kmalloc`'s alignment promise.
  `kernel/dma` and `arch/x86/mm` were added on 2026-12-06, for M1's layer (M1 note, 3.14):
  how Linux maps DMA without an IOMMU, and x86's page attribute calls.
  `kernel/time` was added on 2026-12-06, for M1's time design (M1 note, 3.15): the
  conversions of `time.c`, `msleep`'s rules, `timeconst.bc` and `timeconv.c`.
  `kernel/sched` was added on 2026-12-06, for M1's waits (M1 note, 3.16.2): wait queues
  (`wait.c`), completions (`completion.c`) and the wake-up rules of `core.c`.
  `include/trace/events` was added on 2026-12-06, for M1's threads (M1 note, 3.16.3): the
  prototypes of the tracepoints the kthread worker's lines call.
  `kernel/irq` was added on 2026-12-07, for M1's part 3 step 2: Linux's interrupt core,
  behind the layer's `request_irq` and `free_irq`.
  `arch/x86/pci` was added on 2026-12-07, for M1's part 3 step 4 (M1 note, 3.18.3): x86's
  video ROM shadow, the boot loader's ROM copies and `arch_pci_dev_is_removable`.
  `kernel/rcu` and `Documentation/RCU` were added on 2026-12-06, for M1's RCU (M1 note,
  3.16.4): the flavours' Kconfig, how Linux detects grace periods (`tree.c`,
  `tree_exp.h`), SRCU's algorithm (`srcutree.c`) and the rules (`whatisRCU.rst`).
  `drivers/base` (whole, in place of its `firmware_loader` folder), `drivers/pci` and
  `drivers/i2c` were added on 2026-12-07, for M1's device model (M1 note, 3.18): the driver
  core's devices, reference counts, managed resources and `dev_printk`, the PCI core's
  probe and config-space calls, and the I2C core's transfers.
  `include/acpi` was added on 2026-12-07, for the device model's part 2 (M1 note, 3.18.2):
  ACPICA's types, which `linux/acpi.h` builds on (`acpi_handle`, `actypes.h:424`).
  `drivers/acpi` was added on 2026-12-08, for the device model's part 4 (M1 note, 3.18.4):
  the ACPI utilities amdgpu calls (`utils.c`), the companion rules (`glue.c`), the ACPI
  notifier (`event.c`), the PCI root's IDs (`pci_root.c`) and ACPICA's exception names.
  `drivers/firmware` was added on 2026-12-12, for the device model's part 4, step 2 (M1
  note, 3.18.4): `sysfb.c`, what Linux's `sysfb_disable` does with the firmware's framebuffer.
  `drivers/power/supply`, `arch/x86/coco`, `include/xen` and `arch/x86/kernel/cpu` were
  added on 2026-12-12, for the compile of every ported file (plan, phase 1):
  `power_supply_is_system_supplied`'s answer with no supply (`power_supply_core.c:393-398`),
  `pgprot_decrypted` without memory encryption (`coco/core.c:153-167`), Xen's domain tests,
  and how x86 fills `cpuinfo_x86` from CPUID (`common.c:963-965`, `:1107-1109`).
  `drivers/hwmon` and `fs` were added on 2026-12-13, for the link of the whole add-on:
  hwmon's registration (`hwmon.c:909-1033`) and the VFS blocks of the layer's files
  (`fs/file.c`, `file_table.c`, `libfs.c`), which had been checked against the full build
  clone of the same tag.
  `arch/x86/lib` was added on 2026-12-07, for the device model's part 3 (M1 note, 3.18.3):
  x86's `memcpy_toio`, `memcpy_fromio` and `memset_io` (`iomem.c:96-126`).
  `kernel/irq` was added on 2026-12-07, for step 2 of the same part: what `request_irq`,
  `free_irq`, `disable_irq` and `enable_irq` promise (`manage.c`).
- **OpenBSD:** the GitHub mirror carries only `master`, with no release tags, so it is pinned
  to a commit.
  `sys/kern` and `sys/sys` were added to the sparse checkout on 2026-12-04, for
  `pledge("drm")` (R9 §3).
- **RenkuOS/Source and RenkuOSPorts:** `main` at the date checked.
  RenkuOSPorts was moved on 2026-12-14 from `c26460486` to `e4b0339` (`main` that day), for
  its Mesa recipe as it is now: VK_RENKU_surface and radeonsi on radeon_hd (M5 note).
  RenkuOS/Source's `src/kits/interface` and `src/kits/app` were added to the sparse checkout
  on 2026-12-04, for `BBitmap` and app_server's client memory (R6). `src/kits/game` was
  added the same day, for `BWindowScreen`'s use of the accelerant (R8).
  `src/libs/posix_error_mapper` was added on 2026-12-13, for how
  `B_USE_POSITIVE_POSIX_ERRORS` makes `errno` positive in one library (M2 §7).
  `build/config_headers` was added on 2026-12-05, for the kernel's default `KDEBUG_LEVEL`
  (M1 note, 3.7).
  `src/libs/compat` was added on 2026-12-06, for how RenkuOS's own FreeBSD layer builds
  `msleep`, `wakeup` and `cv_*` on `ConditionVariable` (M1 note, 3.16.2).
  `src/bin/listdev` was added on 2026-12-08, for what `listdev -d` prints of the device
  manager's nodes, read on the AMD test machine (M1 note, §11, ACPI).
  `src/apps/activitymonitor` was added on 2026-12-12, for how ActivityMonitor shows the
  temperatures the layer test reads (its "Temperature" graph source).
  RenkuOS/Source was moved on 2026-12-12 from `ba6f37a4` (hrev60072+1826) to `c661e7e8`
  (hrev60072+2416, 2026-12-10), the newest nightly, so that the test machine and the build VM
  run the source the notes cite. The pin is the nightly's commit, not `main`'s head, because
  add-ons built against private kernel headers must match the kernel they load into (M0 §11).
  Every citation of a file changed between the two was checked with `tools/cite-moves.py`:
  the moved ones were renumbered and compared line by line, and the changed ones were read
  again by hand (M0 §11).
  Moved again on 2026-12-22, to `5e6e94a9` (hrev60072+3426, 2026-12-19), nightly 126, the
  same way and for the same reasons. The kernel's `Team` and `VMCache` structures changed
  between the two, so the add-ons are rebuilt with the move.
- **RenkuOS/PlanAndGovernance:** `main` at 2026-12-04. RenkuOS/Source's `AGENTS.md` defers
  to its `DECISIONS.md` on which licences are accepted, and to `REVIEW.md` on reviews. It has
  no releases.
- **idumych's radeon_hd series:** RenkuOS/Source #739–#749. The pin is the tip of the last
  pull request in the series, #749 (`refs/pull/749/head`, which is the branch
  `radeon-gfx8/11-query-info`; moved there on 2026-12-04). The whole series was merged into
  RenkuOS/Source `main` by 2026-12-03 (`9bb99527` for #749), identical to this pin (R4 §11).
  Since then `main` changed it once, in `dd4c1fd9` (2026-12-07, a security fix, R9 §5.1), so
  at the `renkuos-source` pin it differs in `radeon_hd.cpp`, `radeon_hd_private.h` and
  `render_node.cpp`. The clone is kept so the notes that cite it stay true; new citations use
  `renkuos-source`. Its radeonsi is idumych/mesa-renku, branch `renku/haiku-amdgpu`.
- **atomozero's PowerVR work:**
  - the driver is RenkuOS/Source #712 and #719, pinned to #719's head; both are merged
    since (`2432adf8`, `cd67ef05`, in hrev60072+2416), and the clone is kept for the notes
    that cite it;
  - the Mesa recipes are #725–#730, each its own branch from `main`, pinned to #730's head.
    Fetch the others' branches into the same clone if needed.
- **DXVK v3.2 and vkd3d-proton v3.1:** the newest releases (2026-12-04). They are what the
  research plan's goal runs on, so what they require of a Vulkan driver (R5: timeline
  semaphores) is read from them. DXVK's clone is `dxvk-v3.2` because `dxvk-3.2` in the
  reference directory is an unpacked release tarball used by other work, not a clone.
- **Proton and its Wine, 11.0-3** (2026-12-23): the newest release (`tools/fetch-refs.sh --check`
  is how to look again). Read to compare how Valve's Wine differs from upstream where a game
  misbehaves on RenkuOS. The Wine port itself is based on upstream Wine, not on this.
- **vkd3d-proton v3.2** (2026-12-20): the newest release, and the version a game run on the
  card loads (its log: "applicationVersion: 3.2.0"). Read for buffer sharing (M11 note).
  The 3.1 clone is kept for the notes that cite it.
- **Mesa 26.3.2** (2026-12-21): the newest release (`fetch-refs.sh --check mesa`). Read for
  its fixes since 26.3.1, the version the graphics packages and the Mesa dev branch are on.
  The 26.3.1 clone stays the main pin until the packages move.
- **dxil-spirv 7ce4a2d** (2026-12-21): the commit vkd3d-proton v3.2 pins as its
  `subprojects/dxil-spirv` submodule (`git ls-tree v3.2 subprojects/dxil-spirv`). It turns
  the game's DXIL into SPIR-V, so its output is what RADV compiles. It has no releases, and it
  follows vkd3d-proton's pin rather than a branch, so `follow` is `-`.
- **FFmpeg 9.1, 8.1.3 and 6.1.6** (H, video, 2026-12-15): 9.1 is the newest release. The
  other two are what RenkuOS builds against: the media kit's FFmpeg plugin uses `ffmpeg6`
  (RenkuOSPorts `ffmpeg6-6.1.6.recipe`), and mpv uses `ffmpeg8`
  (`ffmpeg8-8.1.3.recipe`, `mpv-0.41.0.recipe`). Their Vulkan decode and encode paths are
  read at each version. Each `follow` stays on its own series.

## Downloads

Sources that are not git repositories. `tools/fetch-refs.sh` doesn't fetch them: download
each into a new directory `$REFS_DIR/<dir>` and check its SHA-256. Never run a downloaded
installer to unpack it.

| dir | files | from | SHA-256 | why |
|---|---|---|---|---|
| `nvidia-driver-620.85.02` | `NVIDIA-Linux-x86_64-620.85.02-no-compat32.run`, its `.sha256sum`, `license.txt` | `https://download.nvidia.com/XFree86/Linux-x86_64/620.85.02/` | `71fb23fadfbfd219d6eab943fe1f8576605278ab88256bb4e4fdb2d34ef4a81e` (the `.run`, as NVIDIA's `.sha256sum` gives it) | the GSP firmware files the 620.85.02 RM needs, and their licence (R2 §4). The smaller `-no-compat32` package was chosen; that it holds the same firmware as the full package is not checked. Fetched 2026-12-04 |
