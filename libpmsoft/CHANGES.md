# Changes to projectM 2.0.1 (libprojectM) for GodModeU / softgl

Source: `projectM-2.0.1-Source` (the libprojectM tree). `projectm/` here is a
copy of the files needed to build the library; everything not listed below
is byte-identical to upstream (checked with `cmp` against the tarball).
All source edits are inside `#ifdef GODMODEU_SOFTGL` (or `USE_THREADS`) and
marked `/* GodModeU: ... */`, so the tree still builds the upstream way
without that define.

## Source edits (5 files)

1. `Renderer/TextureManager.cpp`
   - No SOIL: `SOIL_load_OGL_texture_from_memory` is defined to return 0
     instead of including `SOIL/SOIL.h`.
   - `getTextureFullpath`: no image loading; width/height 0, texture 0.
   - `loadTextureDir`: returns at once (no texture directory scan).
   Reason: SOIL is not wanted (size, and no image decoder on the target).
   Effect: image textures (the built-in idle textures and presets that name
   an image) are not loaded. A textured custom shape then draws with the
   current feedback texture instead of the image; presets still run.

2. `Renderer/FBO.cpp` (non-FBO fallback path only)
   - Constructor: keep the requested power-of-two `texsize` instead of
     forcing it to `nearestPower2(min(w,h), MINIFY)` (128 for 256x192).
   - `fallbackRescale`: re-specify the existing texture at `texsize` and
     return; upstream allocated a second texture (leaking the first) and
     shrank `texsize` again.
   Reason: pmsoft makes the softgl framebuffer at least texsize x texsize,
   so the first pass fits at the requested size; lets the app choose 256 or
   128 (quality vs speed) and avoids the leak.

3. `projectM.cpp`
   - Frame-rate limiter block compiled out (`#if !defined(WIN32) &&
     !defined(GODMODEU_SOFTGL)`).
   Reason: it calls `usleep()` inside `renderFrame()`; the host app paces
   its own frames.

4. `timer.cpp`
   - Adds `extern "C" unsigned int (*godmodeu_ticks_hook)(void)`; when set,
     `getTicks()` returns it instead of `gettimeofday()` time.
   Reason: lets pmsoft drive projectM on a fixed timestep (deterministic
   tests, or animation tied to rendered frames on a slow CPU). NULL (the
   default) keeps upstream wall-clock behaviour.

5. `projectM.hpp`
   - `#include "pthread.h"` and the mutex/condition/thread members only with
     `USE_THREADS`.
   Reason: no pthread on the Wii U build; those members are only used by
   the `USE_THREADS` code in projectM.cpp, which is already guarded.

## Build-level choices (no source edits)

- `-std=gnu++98`: upstream uses `std::auto_ptr`, `istream == NULL` and C
  `isnan`; newer C++ standards reject these.
- `-fsigned-char`: the parser reads characters into `char` and checks them
  against `EOF` (-1); PowerPC's `char` is unsigned, so the end of a preset
  file would never be seen (GCC warns: case label value is less than minimum
  value for type).
- `-DLINUX`: selects the POSIX code paths (dirent, gettimeofday,
  `<GL/gl.h>`, isnan/fmax in Common.hpp). Also right for devkitPPC/newlib.
- `-DDISABLE_NATIVE_PRESETS`: NativePresetFactory needs `dlopen`.
- `-DCMAKE_INSTALL_PREFIX='""'`: normally set by CMake; only used to build
  the (now skipped) texture directory path.
- `-DGODMODEU_SOFTGL`: enables the edits above.
- Not built / not copied: `NativePresetFactory/`, `Renderer/PerlinNoise.cpp`
  (not used by the renderer in 2.0.1; header kept), `glew.c`/`glew.h`/
  `glxew.h`, `win32-dirent.*`, `carbontoprojectM.h`, `lvtoprojectM.h`,
  `sdltoprojectM.h`, `resource.h`, SOIL, FTGL, Cg. `USE_FBO`, `USE_THREADS`,
  `USE_FTGL`, `USE_CG`, `USE_DEVIL` are all left undefined. omptl falls back
  to its serial versions (no OpenMP).
- `softgl/include/GL/glx.h` is an empty stand-in because `FBO.hpp` includes
  `<GL/glx.h>` under `LINUX`.

## Behaviour set by the wrapper (pmsoft.cpp), not by source edits

- `setPresetLock(true)`: projectM's own timed/beat-triggered switching and
  its soft-cut blending are never used; pmsoft does hard cuts
  (`selectPreset(i, true)`), optionally on a timer (`pmsoft_set_auto`).
  Reason: a soft cut renders two presets at once (double cost) and upstream
  handles a failed preset load badly in that path.
- No shuffle; the folder's presets in file-name order, then the built-in ones in file-name order.

## Later edits

6. `Renderer/RenderItemMatcher.hpp`
   - `MAXIMUM_SET_SIZE` is 64 instead of 1000 with `GODMODEU_SOFTGL`.
   Reason: the matcher (with an 8 MB table of doubles and the Hungarian
   method's tables) is only used for soft cuts between presets, and pmsoft
   only does hard cuts.

7. `Renderer/PerlinNoise.hpp`
   - The two- and three-argument `noise()` now return their value.
   Reason: upstream fell off the end of a function returning float, which is
   undefined; ShaderEngine fills its noise textures with it when projectM
   starts, so on PowerPC it could read garbage or worse. Not under an
   `#ifdef`, since it is a plain bug fix.

8. `MilkdropPresetFactory/MilkdropPreset.cpp`
   - `loadPresetFile` reads a `builtin:/<file name>` path from the presets
     built into the library (`pmsoft_builtin_preset()` in pmsoft.cpp)
     through a `std::istringstream`, then parses it as usual.
   Reason: the presets ship inside the app (presets.bin), so nothing has to
   be copied to the SD card. The same approach as WiiJukebox's build.

## Bundled presets

`presets/` holds the 547 MilkDrop presets that the current WiiJukebox build
embeds, byte-identical; see `presets/README.md` for where they come from.
`tools/pack-presets.py` packs them into `presets.bin`, which
`presets_blob.c` embeds with `.incbin`. pmsoft adds them after any presets
in the folder given to `pmsoft_open()`, skipping a built-in preset whose
file name the folder already has. The folder may be missing or empty.
