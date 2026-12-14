# GPU drivers for RenkuOS

Hardware Vulkan, and then OpenGL through Zink, for RenkuOS on NVIDIA and AMD graphics cards.

RenkuOS already has a complete software graphics stack: Mesa's lavapipe (Vulkan) and llvmpipe
(OpenGL), and `VK_RENKU_surface`, through which Vulkan presents into a `BView`. What it does
not have is a kernel interface that Mesa's hardware drivers can use. This project designs and
builds that, so Mesa's own drivers run on RenkuOS with as few changes as possible:

- **NVK** for NVIDIA GPUs with a GSP (Turing and newer);
- **RADV** for AMD GPUs;
- then **Zink** for OpenGL on top of them.

Programs then present through `VK_RENKU_surface` as they do with lavapipe today. That includes
Wine's Vulkan, DXVK and vkd3d-proton.

## Status

**Research.** No driver code yet. The research plan, `docs/PLAN.md`, is local and not
tracked. Its outcome is `docs/ARCHITECTURE.md`, which compares the possible designs with evidence. Driver
work starts once a design is chosen.

## Layout

```
AGENTS.md            rules for anyone working here, person or coding agent
docs/ARCHITECTURE.md the design options, with evidence, and the bring-up plan
docs/SOURCES.md      the reference sources, each pinned to a release tag or a commit
docs/SETUP.md        what a RenkuOS machine for this work needs
docs/research/       one note per research question, with its sources
tools/fetch-refs.sh  clones the reference sources at their pins
tools/graphics-pkgs.sh  checks or installs the graphics packages on a RenkuOS machine
tools/userland-install.sh  installs userland GPU files (libdrm, RADV) on a test machine, non-packaged
tools/check.sh       finds machine-specific details in tracked files (run by the pre-commit hook)
tools/local.conf.example  this machine's settings (copy to tools/local.conf, not tracked)
```

## Where the work goes

This repository holds the plan, the research notes, test programs and tools. The deliverables
go to RenkuOS's own repositories, following their rules:

- kernel drivers and kernel changes: pull requests to
  [RenkuOS/Source](https://github.com/RenkuOS/Source);
- Mesa, libdrm and other userland packages: recipes in
  [RenkuOS/RenkuOSPorts](https://github.com/RenkuOS/RenkuOSPorts).

## Getting started

```sh
cp tools/local.conf.example tools/local.conf   # then edit it
git config core.hooksPath tools/git-hooks
tools/fetch-refs.sh --dry-run                  # what would be cloned, and where
tools/fetch-refs.sh                            # clone the reference sources
```

Then read [AGENTS.md](AGENTS.md).
