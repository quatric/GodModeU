# libpm4: projectM 4 with shaders on the Wii U (experiment)

This is on the `dev/jaxi-projectm4` branch only. It tries the modern projectM, with each preset's own warp and composite shaders, in place of libpmsoft (projectM 2.0.1 drawn on the CPU, with no shaders). The question is how fast it runs on the console.

## What is in here

| Part | Version | License | What it does |
| --- | --- | --- | --- |
| `projectm/` | projectM 4.2.0 (master 9e26f5b) with its vendored glad, glm, hlslparser, stb_image and projectm-eval | LGPL 2.1 (vendored parts keep their own licenses) | Runs the presets and draws them with OpenGL 3.3 core |
| `gx2gl/` | ExpansionPak/gx2gl 1bb6d1b | MIT | OpenGL 3.3 core written on GX2 |
| `cafeglsl/` (downloaded) | CafeGLSL 1.0.0-rc1 | MIT (built on Mesa) | Compiles GLSL to GX2 shaders on the console; `scripts/fetch_cafeglsl.sh` fetches the prebuilt release and checks its SHA-256 |
| `shim/` | | GPL 3 (GodModeU) | Stand-ins for the few libwhb calls gx2gl makes, so it draws into projectM's own off-screen buffer instead of the screen, and an empty `dlfcn.h` |
| `pm4.cpp`, `include/pm4.h` | | GPL 3 (GodModeU) | The small C API the music player uses: open, frame (draw and read back RGBA), skip, status, close |
| `../libpmsoft/presets.bin` | WiiJukebox's set | see `../libpmsoft/presets/README.md` | The 547 presets WiiJukebox ships (MilkDrop 1 presets from WiiRadio and projectM 2.0.1, minus the ones a tour on a real Wii dropped), the same pack libpmsoft builds in |

Changes to projectM itself: `Logging.hpp/.cpp` drop `thread_local` on the Wii U (an RPX can't hold thread-local data), and stb_image is built with `STBI_NO_THREAD_LOCALS` for the same reason.

`Renderer/Framebuffer.cpp` forgets a removed attachment before it rebuilds the framebuffer's draw buffers. projectM did it the other way round, so after the warp pass the draw buffers still named the motion-vector texture it had just taken off. Desktop drivers draw anyway; gx2gl, like OpenGL 3.3, calls that framebuffer incomplete and dropped every draw into it, so waves, shapes, borders and the whole composite never reached the picture.

Changes to gx2gl (`src/core/gl_shader.cpp`):

- CafeGLSL gives uniform offsets in 32-bit words, its `__cafe_loose_uniforms` block included; gx2gl used them as byte offsets, so in any shader with more than one uniform the later ones landed on top of the earlier ones (projectM's warp shader read an `aspect` of 0 and its geometry came out wrong).
- Each draw gets its own copy of a program's uniform block. The GPU reads the block when it runs the draw, after the frame's later `glUniform` calls for the same program, so every flip copy and blur pass in a frame was using the last values set.

`projectm/generated/` holds the files projectM's CMake build would make (config.h, the version and export headers, the built-in shaders). `gx2gl/generated/gx2gl_proc_table.inc` comes from `tools/gen-proc-table.py`.

## How it runs

GX2 calls have to come from the thread that started GX2, so projectM draws in the music player's own loop, with the screen's present thread held for that long (`screen_gx2_lock()`). Each frame: the newest samples go in, projectM draws into a colour buffer, the GPU copies it to a linear surface and the CPU copies that into the visualizer's RGBA picture.

A new preset comes every 30 seconds, or with button 2. The status line shows the milliseconds per frame, how long the preset took to load (its shaders compile then), and its name. Every preset's numbers go to `sd:/wiiu/apps/GodModeU/pm4.log`: load time, frame count, average and slowest frame, readback time, or why it failed. For the GPU tests the log also has, per preset, the different GL errors seen (0x502 every time is harmless: projectM unbinds an index buffer with no vertex array bound) and, 30 frames in, the mean colour of every texture projectM draws with, read straight from GX2; any shader CafeGLSL refuses is logged with its first error line, and its source goes to `pm4-shaders/` beside the log. For the first five seconds a red bar is drawn over the bottom quarter in OpenGL's coordinates: on the screen it should be at the bottom too.

## What to expect

- Shaders compile when a preset loads, so the player may pause for a moment at each switch.
- The picture might come out upside down; GX2 and OpenGL count rows from opposite ends, and this has not been seen on hardware yet.
- All 547 presets load and draw under Mesa on a PC, so most failures on the console would be in gx2gl or CafeGLSL. They are MilkDrop 1 presets: none brings warp or composite shaders of its own, so projectM draws them all with its built-in ones.

## Building

`make` in the top folder builds it (and fetches CafeGLSL the first time). `make -C libpm4 HOST=1` builds just the projectM part for the PC, for testing presets.
