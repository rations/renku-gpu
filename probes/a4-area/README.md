# A4: can app_server share this area?

The check app_server makes before it offers direct mode, `DirectWindowInfo::CanShare()` (A4
note §3), run outside app_server. This is a probe, not part of a driver.

`a4_area` runs the check on:

- an area it made;
- a clone of that area, as app_server's mapping of a frame buffer is;
- where there is an amdgpu render node, a CPU mapping of a GPU buffer. The gpu module makes
  that a kernel area, as it makes the KMS accelerant's front buffer.

For each one it prints:
- the answer, and the answer expected;
- the area's protection before and after, which must be the same.

For the kernel area it also makes `SetState()`'s own call. That call must be refused, and must
change nothing.

It ends with `PASS` or `FAIL` and a count. Run it as root, as app_server runs:
`get_area_info` then returns the kernel's flags as well, which the check has to mask.

Build on RenkuOS with the RenkuOS libdrm (`make`, with `PKG_CONFIG_PATH` set to libdrm's
`meson-uninstalled` folder for a build tree).
