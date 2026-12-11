# CrabbyGL

A Minecraft-inspired voxel engine I wrote from scratch in C++ and OpenGL 3.3. It also runs in the browser through WebGL 2.

![C++](https://img.shields.io/badge/C++-23-blue?logo=cplusplus)
![OpenGL](https://img.shields.io/badge/OpenGL-3.3-green?logo=opengl)
![WebGL](https://img.shields.io/badge/WebGL-2-990000?logo=webgl)
![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20Linux%20%7C%20Web-lightgrey)
[![Play on itch.io](https://img.shields.io/badge/Play-itch.io-FA5C5C?logo=itchdotio)](https://crabbyfeet.itch.io/crabbygl)

**[Play it in your browser on itch.io](https://crabbyfeet.itch.io/crabbygl)** (Chrome, Edge or Firefox on desktop)

![Demo](docs/CrabbyGL.png)

https://github.com/user-attachments/assets/93e80bbe-9ec6-4425-82a5-5f04bee6d503

## About

I've been fascinated by how Minecraft works since I was a kid, and at some point "how does it actually do that?" turned into "let's build it and find out". CrabbyGL is the result: an infinite block world with caves, biomes, water, lighting and a day/night cycle.

There's no game engine underneath. No Unity, no Godot, no physics library. Chunk streaming, meshing, lighting, water, terrain generation, saving and the UI are all my own code. The only libraries are the small helpers: GLFW for the window, glad, GLM for math, stb_image, stb_perlin, and Dear ImGui for the debug panels.

It's around 12k lines of raw C++ and OpenGL and builds four ways: Visual Studio, MinGW GCC on Windows, GCC + CMake on Linux, and Emscripten for the browser.

Want the details? See [the technical write-up](docs/TECHNICAL.md).

## Highlights

- **Multithreaded chunk pipeline.** Chunks are generated, meshed and saved on worker threads while the game keeps running, with no frame hitches from new terrain.
- **Binary greedy meshing.** Neighbouring faces that look the same are merged into big rectangles, which cuts the number of quads by about 58%.
- **Flood-fill (BFS) lighting.** Sunlight and block light (glowstone) spread block by block, and removing a light source un-lights the area correctly.
- **Water that flows.** Sources, flowing water and waterfalls, simulated at 20 ticks per second.
- **Procedural terrain** with mountains, overhangs, caves, ores, six biomes and three kinds of trees.
- **Region-file saves.** Only the chunks you change get saved, compressed about 26×.
- **Built-in profiler**, used to find and fix the real bottlenecks instead of guessing.
- **Checked with sanitizers.** ThreadSanitizer, AddressSanitizer and UBSan found zero data races, deadlocks or memory errors.

## Performance

Measured with the built-in profiler (`K`) on my PC: an i7-9700K with Intel UHD 630 integrated graphics. View distance 20, about 1,400 chunks loaded, new chunks still streaming in, over 3,600 frames:

| | Frame time |
|---|---|
| Average | 4.87 ms (206 FPS) |
| p50 (typical frame) | 4.48 ms |
| p99 | 7.23 ms |
| p99.9 | 11.7 ms |
| Worst frame | 18.0 ms |

The p99 means 99 out of 100 frames are faster than that. I watch the slow frames more than the average, because a single hitch is what you actually feel while playing. Even the worst frame stays above 55 FPS.

Almost all of the frame is the GPU drawing (about 4 ms). The CPU side takes under 1 ms, because the heavy work (terrain, meshing, saving) happens on the worker threads.

### Other numbers

These were measured at view distance 8:

| What | Result |
|---|---|
| Greedy meshing | 58% fewer quads (2.4×) than drawing every visible face as its own quad |
| Vertex memory on the GPU | 11.8 MB down to 4.7 MB for the same world |
| Frustum culling | 57.8% of loaded chunks skipped each frame (197 down to 83 draw calls) |
| Saved chunks | about 26× smaller (64 KiB down to about 2.5 KiB per edited chunk) |

### What the profiler taught me

Before the profiler I was mostly guessing. Once I could see the numbers, a few things surprised me:

| What I saw | What it actually was | What I did |
|---|---|---|
| Chunks appeared slowly | Workers finished about 1,200 meshes a second, but the renderer only uploaded 4 per frame. Over 5,500 finished meshes piled up waiting | Removed the upload cap |
| A 1.65 s freeze at startup | Not terrain generation (the load workers were about 5% busy). It was water waking up, see below | Fixed the water, and cut the load workers from 4 to 2 |
| Random 30 to 80 ms spikes while flying | Every newly loaded chunk woke up all of its border water, even though nothing could flow | Only wake water next to chunks that were loaded from disk or edited |
| Frame rate dropping at long view distances | The GPU, not the CPU. GPU time grew in a straight line with the amount of terrain drawn | Lowered the default view distance to 16 |

The water fix made the biggest difference (view distance 16, flying fast):

| | Before | After |
|---|---|---|
| Physics tick p99 | 33.5 ms | 0.03 ms |
| Frame p99 | 30.2 ms | 15.8 ms |
| Frame p99.9 | 40.5 ms | 16.9 ms |
| Worst frame | 44.5 ms | 19.9 ms |

It works because freshly generated water is always already at rest: terrain generation fills every hole up to sea level, and caves keep a solid roof under oceans and lakes. Only water loaded from a save, where you might have dug next to it, can actually move.

## Architecture

### Threads

The engine runs on a handful of threads. Each one has a clear job:

```
Main thread       window events, keyboard and mouse
Renderer thread   owns the world: physics, lighting, streaming, drawing
Load workers (2)  generate new chunks or read them from disk
Mesh workers (4)  turn chunk blocks into triangles
Save worker  (1)  writes changed chunks to disk
```

The most important decision was letting the **renderer thread own the world**. It's the only thread that changes a chunk once that chunk is part of the world. That one rule removed most of the locking problems I would have had otherwise.

The workers never touch the live world. A load worker builds a brand-new chunk on its own, then drops it into a "staging" area. Once per frame the renderer picks up everything waiting there and adds it to the world. Meshing works the same way: workers build vertex data, and the renderer uploads it to the GPU. The handoff is just a swap, so it stays cheap no matter how much work the workers finished.

A few more rules keep it safe:

- Each chunk has its own read/write lock. Mesh workers only ever read.
- A chunk that is being meshed (or is a neighbour of one) can't be unloaded until the job is done.
- Saving works on a copy of the chunk's blocks, so the save thread never touches a real chunk.

Mesh workers lock a chunk and its 8 neighbours for reading, and those 9 chunks are pinned so none of them can unload mid-job.

I ran ThreadSanitizer over all of this while playing: flying around, breaking blocks, letting water flow across chunk borders, saving and quitting. It reported no races and no deadlocks.

### Code layout

```
World            chunk map, block access, deciding what to load and unload
├── ChunkLoader      load worker pool
├── MeshScheduler    mesh worker pool
├── ChunkStorage     save worker + region files
└── ChunkRenderer    GPU meshes, frustum culling, drawing

Game             player, inventory, block editing, day/night
Renderer         sky, sun/moon, UI, framebuffer
DebugUI          the F3 window
FrameProfiler    the K profiler panel
```

## Features

### Infinite world

The world is made of 16 × 256 × 16 chunks that load around you as you move and unload behind you. Everything is done nearest-first (loading, meshing, uploading), so the ground under you fills in before the far hills.

### Binary greedy meshing

Drawing every visible block face as its own quad works, but it's a lot of quads. Greedy meshing merges neighbouring faces into the biggest rectangles it can. The "binary" part means each row of a layer is stored as a 16-bit mask, so finding the next face to merge is a single bit-scan instruction instead of a loop.

Two faces only merge if they look exactly the same: same block, same lighting, same ambient occlusion. To check that quickly, each face's look (block, 4 AO values, 4 light values, biome tint) is packed into one 64-bit key, and faces merge only when their keys match. You can see this with the wireframe view (`J`):

| Uniform light: big merged quads | After placing a glowstone: no merging |
|---|---|
| ![Merged](docs/greedy_uniform.png) | ![Unmerged](docs/greedy_glowstone.png) |

On the right, the glowstone gives every ring of blocks around it a different light level, so none of them can merge anymore. That's expected: merging them would wipe out the light gradient.

### Lighting

Sunlight and block light are both spread with a breadth-first flood fill, one block at a time, getting one level darker per step. Sunlight going straight down doesn't lose any strength, so open shafts stay bright. Removing light is the tricky part: the engine walks outward clearing light, and wherever it runs into light from another source, it spreads that light back in.

On top of that there's smooth lighting (each vertex averages the light around it) and ambient occlusion in corners.

### Water

Water is a simple cellular automaton running at 20 ticks per second. Sources spread out into flowing water that gets weaker each block, water falls before it spreads sideways, and flowing water heads toward the nearest drop, so it finds edges. Two sources next to each other make a third, like in Minecraft. Sand and gravel fall too.

### Terrain generation

I followed the ideas from Henrik Kniberg's talk on Minecraft's terrain and built it up in stages:

1. Large noise maps for continents, erosion, and peaks and valleys give the overall shape
2. 3D noise adds overhangs and cliffs
3. Surface blocks: grass, sand beaches, stone peaks, snow caps
4. Caves: big "cheese" caverns and long "spaghetti" tunnels
5. Ores and gravel
6. Biomes from temperature and humidity: plains, forest, birch forest, taiga, snowy tundra and desert
7. Trees, grass and flowers

It's all seeded and deterministic, so the same seed always gives the same world.

### Saving

Untouched chunks aren't saved at all, since regenerating them from the seed is cheaper. Chunks you change are compressed and stored in region files (32 × 32 chunks per file). A write never overwrites the old copy in place, so a crash halfway through a save can't corrupt your world. Chunks are run-length encoded with a CRC-32 check, so a corrupted save is detected and skipped instead of crashing.

### Day and night

A 10-minute cycle with a sky gradient, sunsets, a sun, a moon and stars. The darkness is done in the shader, so night falls without relighting a single chunk.

### UI

The hotbar and inventory are hand-made in OpenGL (drag and drop, icons, a hover highlight). Dear ImGui is only used for the debug and profiler windows.

### Profiler

Press `K` for a profiler I built into the engine. It shows frame-time percentiles (not just the average, since the occasional slow frame is what you actually notice), CPU time per section, worker load, queue sizes, memory and GPU time.

The profiler revealed several things, see [what the profiler taught me](#what-the-profiler-taught-me) above.

## Building

```bash
git clone https://github.com/Crabbypixel/CrabbyGL.git
cd CrabbyGL
```

Run the game from the repo root, because it loads `assets/` from there. You'll need a GPU with OpenGL 3.3.

### Windows (Visual Studio)

Open `CrabbyGL.sln` in Visual Studio 2026, choose `Release | x64`, and build.

### Windows (MSYS2 + MinGW GCC)

No Visual Studio needed. Install [MSYS2](https://www.msys2.org/), open the **MSYS2 UCRT64** shell, go to the repo folder and run:

```bash
pacman -S --needed git mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/CrabbyGL.exe
```

### Linux / WSL (GCC + CMake)

You need **GCC 14 or newer** (the code uses C++23's `<print>`) and CMake 3.20 or newer. The commands below are for **Ubuntu 24.04 or newer**. Ubuntu 22.04 doesn't ship GCC 14, so upgrade or install it from the `ppa:ubuntu-toolchain-r/test` PPA. GLFW is downloaded and built automatically.

```bash
sudo apt install g++-14 cmake ninja-build libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl-dev
CC=gcc-14 CXX=g++-14 cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGLFW_BUILD_WAYLAND=OFF
cmake --build build
cmake --build build --target run
```

### Browser (Emscripten)

To just play it, open the [itch.io page](https://crabbyfeet.itch.io/crabbygl). To build it yourself, install the [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html) first. CI uses version 7.0.3, and newer versions work too.

```bash
git clone https://github.com/emscripten-core/emsdk.git ~/emsdk
~/emsdk/emsdk install 7.0.3
~/emsdk/emsdk activate 7.0.3
source ~/emsdk/emsdk_env.sh

emcmake cmake -S . -B build-web -DCMAKE_BUILD_TYPE=Release
cmake --build build-web
python3 web/server.py build-web
```

Then open http://localhost:8000 in Chrome, Edge or Firefox. Use `web/server.py` rather than a plain file server: the game uses threads, which need special headers that this script sends. Safari isn't supported, and nothing is saved in the browser.

## Controls

| Key | Action |
|---|---|
| `W` `A` `S` `D` | Move (double-tap `W` to sprint) |
| `Space` | Jump, double-tap to toggle flying |
| `Shift` / `Ctrl` | Fly down / sprint |
| Left / right click | Break / place block |
| Middle click | Pick block |
| Scroll | Change hotbar slot |
| `E` | Inventory |
| `Q` | Remove held item |
| `C` | Zoom |
| `X` | Spectator mode (no collision) |
| `F3` / `K` | Debug window / profiler |
| `G` / `J` / `H` / `F` | Chunk borders / wireframe / ambient occlusion / fog |
| `L` | Pause time of day |
| `P` | Pause |
| `Esc` | Quit (release mouse in the browser) |

Startup settings like window size, view distance and thread counts are in `config.ini`, which the game creates the first time you run it.

## What I'd do next

The project is finished as v1, but there's plenty I'd still like to try:

- Level of detail for far-away terrain (the GPU is the bottleneck now)
- Smaller vertices and back-face culling to cut GPU work
- Saving in the browser
- Random world seeds, and saving the seed and time of day with the world
- Entities and mobs, if this ever turns into a game

## Thanks

These helped me a lot:

- [LearnOpenGL](https://learnopengl.com/)
- [Fast flood fill lighting in a blocky voxel game](https://www.reddit.com/r/gamedev/comments/2iru8i/fast_flood_fill_lighting_in_a_blocky_voxel_game/)
- [Ambient occlusion for Minecraft-like worlds](https://0fps.net/2013/07/03/ambient-occlusion-for-minecraft-like-worlds/) (0fps)
- [Binary greedy meshing](https://www.youtube.com/watch?v=qnGoGq7DWMc) (YouTube)
- [Henrik Kniberg's talk on Minecraft terrain](https://www.youtube.com/watch?v=ob3VwY4JyzE)
- [Making maps with noise functions](https://www.redblobgames.com/maps/terrain-from-noise/) (Red Blob Games)

## License

MIT, see [LICENSE](LICENSE). The libraries in `externals/` keep their own licenses.

---

*Inspired by Minecraft. Not affiliated with Mojang or Microsoft.*
