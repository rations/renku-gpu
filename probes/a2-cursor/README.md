# a2-cursor

Checks that the display node keeps the cursor ioctls to its master (A2 note 4).

`a2_cursor /dev/graphics/<node>` opens the node as a second client while app_server is the
master, prints the cursor plane's size (`DRM_CAP_CURSOR_WIDTH` and `HEIGHT`), and sends
`DRM_IOCTL_MODE_CURSOR` to the first CRTC twice: with no flags, and as a move. `PASS` when
both are refused with EACCES.

Build it on RenkuOS with `make`, with `PKG_CONFIG_PATH` pointing at the RenkuOS libdrm.
