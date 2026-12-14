# M10: an offscreen OpenGL render, compared with llvmpipe

The render half of M10's gate (ARCHITECTURE §10.2; M10 note §4). This is a probe, not part of
a driver.

## What it does

`m10_gl render <out.ppm>`:

- **Setup.** It makes a `BApplication`, because Haiku's EGL driver draws into `BBitmap`s,
  which need an app_server connection.
- **The display.** It takes EGL's default display, as `BGLView` does, and binds the OpenGL
  API.
- **The context** is made current on a 16×16 pbuffer.
- **What it prints:**
  - EGL's vendor;
  - `GL_VENDOR`, `GL_RENDERER` and `GL_VERSION`. These say which driver drew.
- **The picture** is M5's, drawn with a GLSL 1.30 program into a 256×256 RGBA8 framebuffer
  object:
  - a 96×96 square in one flat colour;
  - a triangle whose colour is interpolated between red, green and blue.
- **The result** is read back with `glReadPixels` and written as a PPM, top row first.

`m10_gl compare <a.ppm> <b.ppm>` works like `m5_render compare`:

- it counts the pixels each picture drew;
- it counts the pixels that differ, and the largest difference in any channel;
- it says `MATCH` when no channel differs by more than 1.

Each picture should draw 20,864 pixels, as M5's does.

**The driver's messages** are printed on stderr as `gl message:` lines, when the context
offers `glDebugMessageCallback`. The probe asks for a debug context, and makes do without one
if it is refused.

## The load

One draw of 9 vertices, and a read-back of 256 KiB. It runs in well under a second.

## Building and running

It builds on RenkuOS with `make`. That needs the libglvnd and Mesa development packages
(docs/SETUP.md).

**To try an EGL vendor library without installing it,** name its JSON file in
`__EGL_VENDOR_LIBRARY_FILENAMES` (libglvnd's `src/EGL/libeglvendor.c`). A relative
`library_path` in that file is taken from the JSON file's folder.

**To choose the driver:**
- `RENKU_RADEONSI=0` makes the Haiku EGL driver use software (llvmpipe) even where radeonsi
  could run.
- Over ssh `LIBRARY_PATH` starts empty, so give it in full.
