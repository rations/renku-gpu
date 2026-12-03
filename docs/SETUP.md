# Setting up a RenkuOS machine for this work

## The graphics packages

Every RenkuOS machine used here needs this Mesa, Vulkan loader and libglvnd, with
`VK_RENKU_surface`:

| Package | Version | What it is |
|---|---|---|
| `mesa` | 26.3.1-5 | Mesa: llvmpipe, EGL |
| `mesa_devel` | 26.3.1-5 | Mesa's headers |
| `mesa_eglvnd` | 26.3.1-5 | Mesa's EGL vendor library for libglvnd |
| `mesa_lavapipe` | 26.3.1-5 | lavapipe, with the RenkuOS surface |
| `vulkan_headers` | 1.4.369-3 | Vulkan headers with `VK_RENKU_surface` |
| `vulkan_loader` | 1.4.369-3 | the Vulkan loader with the RenkuOS surface |
| `vulkan_loader_devel` | 1.4.369-3 | its development files |
| `libglvnd` | 1.7.0-5 | the GL vendor-neutral dispatch library |
| `libglvnd_devel` | 1.7.0-5 | its development files |

`tools/graphics-pkgs.sh` reads this table.

**Why they aren't in RenkuOS's repositories yet.** Their recipes are merged into
[RenkuOSPorts](https://github.com/RenkuOS/RenkuOSPorts), but RenkuOSPorts has no x86_64
build bots yet. So the x86_64 package repository still serves the older Mesa (22.0.5), which
has no `VK_RENKU_surface`. Until it serves these, install them as one of the following:

- **Copies built elsewhere.** Set `GRAPHICS_PKGS_FROM` in `tools/local.conf` to a local
  directory holding the `.hpkg` files, or to `host:dir` on a RenkuOS machine that has them.
  A machine where they are installed keeps them in `/boot/system/packages`. Then run:

  ```sh
  tools/graphics-pkgs.sh install <host>
  ```

  It prints the machine's pkgman rollback state, copies the nine files to `/tmp` there, and
  runs `pkgman install` on them.

- **Built from the recipes** on a RenkuOS machine with a RenkuOSPorts checkout and
  `haikuporter`:

  ```sh
  haikuporter -y vulkan_headers vulkan_loader libglvnd mesa
  ```

  Then install the `.hpkg` files from its `packages/` directory with `pkgman install`.

**Checking them.** Run:

```sh
tools/graphics-pkgs.sh check <host>
```

It compares the installed versions with the table. On the machine itself,
`vulkaninfo | grep VK_RENKU_surface` should list the instance extension.

When RenkuOSPorts serves x86_64 packages, this section shrinks to `pkgman install` and the
table moves to whatever versions the repository has.

## A machine for driver tests

- **RenkuOS on a disk of its own.** Leave the other disks alone (AGENTS.md §6).
- **ssh enabled,** with a key, and a `Host` entry on the machine you work from. Put that alias
  in `tools/local.conf` as `RENKU_TEST_HOST`.
- **A driver under test goes in as a non-packaged add-on** under
  `/boot/system/non-packaged/add-ons/kernel/drivers/`, with its `bin/` file and the `dev/`
  symlink. Then the boot menu's safe mode option "Disable user add-ons" starts the machine
  without it.
- **Before installing anything, note the rollback state** that `pkgman` lists. Packages can
  then be put back by booting that state.
- **After every boot of a driver under test,** read `/boot/system/var/log/syslog` over ssh.

## A machine for building

A RenkuOS virtual machine is fine for building and for research that runs no driver. It can't
test a driver unless a GPU is passed through to it. Put its ssh alias in `tools/local.conf` as
`RENKU_BUILD_HOST`. It needs the graphics packages too, since Mesa is built against them.
