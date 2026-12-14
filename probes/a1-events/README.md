# A1: does the display node deliver DRM events?

`a1_events /dev/graphics/<node> [count]` opens the display node as a second client, so the
master (app_server) is left alone. On each active CRTC in turn it asks for one vblank event
at a time (`drmWaitVBlank` with `DRM_VBLANK_EVENT`), waits for it with `select()` and reads
it with `drmHandleEvent()`. It prints how many arrived, the mean and longest gap, and whether
the sequence numbers went up. `PASS` when all of them came, in order, each within 50 ms of
the one before. Default 60 events, about one second at 60 Hz.

This is the path the accelerant's flips will use (A1 note): `select` on the node is the
node's `drm_poll` bridge, and `read` is `drm_read` (M2 note §2). It never sets a mode or
flips, and asks for nothing a client without master may not.

Build on RenkuOS with the RenkuOS libdrm (`make`). Load: none on the GPU; one wake-up per
refresh for about a second.
