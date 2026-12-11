# CrabbyGL: technical write-up

The full version of the [README](../README.md), with all the details.

> A Minecraft-inspired voxel engine built entirely from scratch in **C++ and OpenGL 3.3**, also running in the browser on **WebGL 2**

![C++](https://img.shields.io/badge/C++-23-blue?logo=cplusplus)
![OpenGL](https://img.shields.io/badge/OpenGL-3.3%20Core-green?logo=opengl)
![WebGL](https://img.shields.io/badge/WebGL-2-990000?logo=webgl)
![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20Linux%20%7C%20Web-lightgrey)
![Sanitizers](https://img.shields.io/badge/TSan%20%7C%20ASan%20%7C%20UBSan-clean-brightgreen)
![Build](https://github.com/Crabbypixel/CrabbyGL/actions/workflows/build.yml/badge.svg?branch=development)
![Status](https://img.shields.io/badge/Status-v1%20complete-blue)
[![Play on itch.io](https://img.shields.io/badge/Play-itch.io-FA5C5C?logo=itchdotio)](https://crabbyfeet.itch.io/crabbygl)

**Play it in your browser: [crabbyfeet.itch.io/crabbygl](https://crabbyfeet.itch.io/crabbygl)** (Chrome, Edge or Firefox on desktop)

---

## Introduction

CrabbyGL is a fully custom voxel world engine: no game engine, no Unity, no Godot, no
rendering framework, no physics library. Every system is written from scratch: chunk
streaming, worker thread pools, greedy mesh building, flood-fill lighting, fluid simulation,
AABB physics, region-file persistence, procedural terrain with caves and biomes, a day/night
sky, the UI, an in-engine profiler, and the entire rendering pipeline.

~12,200 lines of engine C++ and 13 GLSL programs. One codebase builds three ways: **MSVC**,
**GCC + CMake** (Windows MinGW, Linux, WSL) and **Emscripten** (browser), and CI builds the GCC
and browser targets on every push.

Version 1 is complete: every feature is in, and a final review pass fixed bugs, modernized the
code to C++23 and split the two largest files into small single-purpose classes.

---

## Motivation

I have been fascinated by how Minecraft works since I was 13. CrabbyGL is my attempt to find out
by building every piece of it myself.

---

## Demo

![Demo](CrabbyGL.png)

https://github.com/user-attachments/assets/93e80bbe-9ec6-4425-82a5-5f04bee6d503

---

## Highlights

| | |
|---|---|
| **Threading** | 9 threads by default, **zero data races, zero deadlocks, zero memory errors, zero UB** under TSan, ASan + UBSan and Valgrind. See [Verification](#verification) |
| **Frame time** | View distance 16 on an Intel UHD 630 (integrated GPU, i7-9700K), full-speed flight while chunks stream: **96 FPS average, p99 15.8 ms, worst frame 19.9 ms** (measured 2026-11-29, before caves, trees and biomes). See [Profiling](#profiling) |
| **Greedy meshing** | **58% fewer quads** (2.4×) on top of exposed-face culling |
| **GPU memory** | **11.8 MB → 4.7 MB** of vertex data for the same geometry |
| **Frustum culling** | **57.8% of loaded chunks discarded per frame** (197 → 83 draw calls) |
| **Saves** | Edited chunks compress **26×** (64 KiB → ~2.5 KiB average) with a custom RLE codec, 1,024 chunks per region file, crash-safe copy-on-write writes |

Meshing, memory and culling numbers were measured at view distance 8. The "58% fewer quads"
baseline is faces that **already survived exposed-face culling**, not all six faces of every
cube, so it isolates the merging win.

---

## Profiling

The engine has a built-in profiler (`K`), written from scratch as an ImGui panel. It measures
every stage of a frame, every worker job and the GPU, so performance decisions come from
numbers rather than guesses.

| What | How it is measured |
|---|---|
| **Frame time** mean, p50, p95, p99, p99.9, max | Last 4,096 frames in a ring buffer, nearest-rank percentiles recomputed every 0.5 s. 4,096 frames means p99.9 rests on ~4 real frames, not 1 |
| **CPU sections** | RAII scoped timers around Physics, Lighting, Streaming, Commit, Sync and Draw, summed per frame |
| **Physics per tick** | Kept separate from per-frame cost: a frame can run 0 to 5 ticks, and the budget that matters is 50 ms per tick at 20 TPS |
| **Worker jobs** | Terrain gen, disk load, local lighting, meshing and disk save cost per job, **pooled across the workers** of each pool through a mutex-guarded sample sink, drained by the renderer |
| **Throughput and utilization** | Jobs per second, and busy time / (window × workers), so a pool that is overkill or saturated shows up directly |
| **Queue depths** | Load queue, mesh queue, finished meshes waiting for upload, saves in flight |
| **Memory** | Process RAM (OS query per platform), chunk storage and GPU mesh bytes, sampled every 0.5 s |
| **GPU time** | `GL_TIME_ELAPSED` timer queries in a 4-deep ring, read 4 frames late, so the profiler never stalls the CPU waiting for the GPU it is measuring |

Design choices that matter:

- **Percentiles, not just averages.** One 100 ms hitch in 4,096 frames moves the mean by 0.02 ms
  but is exactly what the player feels. The tail (p99, p99.9) is the number to optimize.
- **Pooled worker samples.** The workers pull from one queue and are interchangeable, so
  "which thread ran it" carries no information. The distribution of per-job cost does.
- **`steady_clock`, not `system_clock`.** The frame clock originally used `system_clock`, which can
  jump with NTP or a clock change and produce negative or huge frame times.
- **CPU submit time is not GPU time.** Draw calls return as soon as commands are queued, so the
  CPU "Draw" section says nothing about how long the GPU took. Only timer queries do.

### What it found

Measured on an i7-9700K with Intel UHD 630 integrated graphics.

| Finding | Evidence | Action |
|---|---|---|
| **Mesh upload cap was the streaming bottleneck** | Workers finished ~1,200 meshes/s, the renderer uploaded 4 per frame (~200/s). **5,565 finished meshes** piled up waiting | Removed the cap: the backlog drains to ~0 |
| **The 1.65 s startup hitch was not terrain generation** | First frame = Commit 969 ms + Physics 852 ms (5 catch-up ticks × 170 ms). Generation workers sat at ~5% utilization | Pointed at the water wake cost below. Load workers cut from 4 to 2 |
| **Water woke up on every chunk load** | Physics tick p99 33 ms at view 16, spikes to 81 ms at view 27, while nothing visibly flowed | Fixed, see below |
| **Rendering is GPU-bound and geometry-limited** | View 27: GPU p50 21 ms vs CPU 11.8 ms. View 16: GPU 7.2 ms (0.34×) for 0.35× the chunks, so GPU time is linear in drawn geometry | Default view distance lowered to 16 |

### Fix: water wake on chunk load

When a chunk streamed in, physics scheduled every water cell on its border, plus the facing
column of each neighbour, for evaluation on the next tick. A view-16 world streams dozens of
chunks per second, each with thousands of ocean cells at sea level, and every one of those
evaluations found nothing to do.

Generated water is always at rest by construction: terrain generation fills every open cell up to
sea level, so there is never a gap for it to flow into. Only water loaded from disk (a player may
have dug next to it before saving) or water next to an edited chunk can actually move. Each chunk
now carries a `fromDisk` flag, set by the load worker before the staging handoff, and physics only
wakes the borders where one side is from disk or modified.

| View 16, fast flight | Before | After |
|---|---|---|
| Physics tick p99 | 33.5 ms | **0.03 ms** (max) |
| Commit p99 (chunk hand-off, includes the wake) | 15.6 ms | **3.2 ms** |
| Frame p99 | 30.2 ms | **15.8 ms** |
| Frame p99.9 | 40.5 ms | **16.9 ms** |
| Worst frame | 44.5 ms | **19.9 ms** |

Verified in a standalone harness first: a 12 × 12 grid of streamed ocean chunks went from 80 ms of
physics to 0.1 ms with zero block writes, while a pit dug next to a newly loaded ocean still fills
correctly. ASan and UBSan clean.

This adds one invariant: **terrain generation must produce water that is already at rest**. Caves
respect it: they keep a solid 5-block roof under oceans, lakes and beaches, and there are no
aquifers.

---

## Binary Greedy Meshing

Instead of emitting one quad per visible block face, coplanar faces are merged into the
largest possible rectangles. Each layer is scanned into a `uint16_t` bitmask per row, and
runs are found with a hardware count-trailing-zeros instruction:

```cpp
const int col = std::countr_zero(mask);   // O(1) jump to next unmeshed face
```

Faces merge only when **every** visual property matches: block type, all four AO values,
overlay flag, quad-flip orientation, all four per-vertex light values and the biome tint,
packed into one 64-bit key:

```cpp
// bits 0-7 type | 8-15 ao | 16 overlay | 17 flip | 18-49 light[4] | 50-52 biome
```

### Seeing it work: the glowstone test

The merge key makes the optimization directly visible. Wireframe mode (`J`) shows the actual
triangles being rendered:

| Uniform light — fully merged | Glowstone added — merging breaks down |
|---|---|
| ![Merged](greedy_uniform.png) | ![Unmerged](greedy_glowstone.png) |

**Left:** a flat platform under uniform sky light. Every block shares the same light level, so
the entire surface collapses into a handful of large quads.

**Right:** the same platform after placing a **glowstone** block. Block light falls off by one
level per block from the source, so each ring of blocks around it carries a *different* light
value. Different light means a different merge key, so **no two neighbouring faces can merge**
and the wireframe collapses into a dense per-block grid.

This is correct behaviour, not a bug: merging across differing light levels would destroy the
lighting gradient. Merge rate is bounded by how much per-face variation the shading model
carries. Large uniform surfaces (the common case) merge perfectly; lit, detailed areas fall
back toward one quad per face.

---

## Features

### Infinite World Streaming

The world is split into **16 × 256 × 16 block chunks** (65,536 blocks each). As the player
moves, new chunks are generated or loaded in the background and distant ones are unloaded.

- View distance **16 chunks**, unload distance **18** in a desktop Release build (8 / 12 in Debug
  and in the browser). The gap is hysteresis, so standing on a chunk boundary doesn't thrash
  load/unload. The `F3` window has a slider to change it at runtime (2 to 48 on desktop, 2 to 12
  in the browser), and `config.ini` can set a startup value
- **Nearest-first everywhere:** load requests, mesh jobs and GPU uploads are all sorted by distance
  to the player, so the terrain around you fills in first
- Chunks live in a hash map keyed by `(chunkX, chunkZ)` with a boost-combine + Murmur3 finalizer
  hash, since sequential grid coordinates cluster badly under naive hashing
- **128 KiB per chunk** resident: 64 KiB blocks + 64 KiB light. AO is recomputed on every mesh
  build instead of cached: the old 384 KiB/chunk AO cache was 75% of chunk memory, gave no
  measurable speed-up and could go stale

### Multithreaded Architecture

```
OS Main Thread          → GLFW event polling, keyboard state, UI event queue
Renderer Thread         → owns the OpenGL context AND the world state:
                          physics tick, lighting BFS, streaming, mesh upload, draw

  Load Workers   (×2)   → region-file reads or terrain generation + local light BFS
  Mesh Workers   (×4)   → greedy mesh building (CPU only, read-only on chunks)
  Save Worker    (×1)   → chunk snapshots → RLE → region files (never blocks the frame)
```

Two load workers, not four, is a measured choice: the profiler showed the load pool at about 5%
utilization while the mesh pool ran near 63%, so extra load threads only added contention. Both
pool sizes can be changed in [`config.ini`](#configuration).

A deliberate design point: the **renderer thread owns the world**, not the OS main thread. The
main thread does nothing but pump GLFW events and publish input through a mutex-guarded key
buffer and a UI event queue. This keeps the world single-owner, so no world data structure
needs locking against the frame loop.

Worker safety rests on a few rules:

- **Single writer.** Once a chunk is committed to the world, only the renderer writes it, holding
  at most one chunk's exclusive lock at a time
- **Per-chunk `std::shared_mutex`.** Mesh workers take shared locks on a chunk and its 8
  neighbours; block edits take the chunk exclusively. Workers never take exclusive locks
- **Staging handoff.** Workers never touch live world containers. They build private objects and
  push them into staging maps that the renderer swaps out wholesale once per frame, so the
  critical section is O(1) regardless of how much work was produced
- **Neighbour-aware pinning.** A mesh job captures raw pointers to a chunk *and its 8 neighbours*;
  all nine are pinned against unload until the job completes
- **Saves are snapshots.** The save worker never sees a `Chunk`, only a copy of its blocks taken
  on the renderer thread, so a chunk can be unloaded the same frame its save is queued
- **No reload during save.** A per-coordinate in-flight counter keeps a chunk from being reloaded
  until every queued snapshot of it is on disk

In the browser the same 7 workers run as pthreads (`SharedArrayBuffer`), and the browser main
thread drives input + frame from `requestAnimationFrame`.

### Code Organization

The two files that held the core logic (`World` and `Main`, about 1,000 lines each) were split
for readability, with zero behaviour change. The rule: **one class per thread pool or owned
resource**, so each class has one owner thread story.

```
World            → chunk map, block access, streaming policy, commit of new chunks
├── ChunkLoader      load worker pool: request queue (nearest-first), staging, reservations
├── MeshScheduler    mesh worker pool: job queue, neighbour pinning, finished-mesh staging
├── ChunkStorage     save worker, autosave, region-file store, saves-in-flight tracking
├── ChunkRenderer    GPU side: per-chunk opaque + water meshes, atlas, frustum culling, draw
└── ChunkMap.h       types shared by the above (chunk map, hash, neighbour offsets)

Window (Main.cpp) → input wiring only, on top of the OpenGL_3D window/thread core
├── Game             simulation: world, player, inventory, day/night, block edits
├── Renderer         every frame-level GL object: framebuffer, UBO, sky, sun/moon, UI
├── DebugUI          ImGui backend and the F3 debug window
└── FrameProfiler    section timers, frame/tick/GPU rings, the K profiler panel
```

`World.cpp` went from 1,059 to ~460 lines and `Main.cpp` from 955 to ~290. TSan and ASan were
re-run after the split (see [Verification](#verification)).

### Errors and Logging

- `Log::Info / Warn / Error` (`std::format` strings) print to `stderr` and to `crabbygl.log` in the
  working directory, each line timestamped
- One rule for failures: initialization errors (shaders, textures, framebuffer) **throw**. The
  renderer thread catches, hands the exception back to the main thread, and `main()` reports it
  and exits with a failure code. Nothing calls `exit()` from inside the engine
- Expected failures that the game can survive return `std::expected` or `std::optional` instead:
  a corrupt chunk blob, a bad inventory file or an unreadable region entry is logged and skipped

### World Generation

Seeded, deterministic, generated lock-free on the load workers: the generator is immutable after
construction, so every load worker shares it with zero locking. Modelled on the
continentalness / erosion / peaks-and-valleys approach from Minecraft 1.18, built up in seven
stages:

1. **Shape.** Three noise fields (continentalness, erosion, peaks & valleys), each mapped through
   a monotone cubic spline: continentalness sets base height (ocean → coast → inland), erosion
   sets how much relief a region gets, peaks & valleys lifts summits and cuts valleys below sea
   level into rivers and lakes. Detail fBm on top, ridged noise for jagged crests on low-erosion
   summits
2. **3D density** with a per-column squash factor, sampled on a coarse 4 × 4 × 4 grid and
   trilinearly interpolated, so mountains get overhangs while coasts and sea floors stay calm
3. **Surface rules** by height, slope and region: grass and dirt, sand beaches, stone cliffs and
   peaks, gravel and clay sea and lake beds, snow caps above a temperature-dependent snow line
4. **Caves** in the Kniberg style: "cheese" caverns plus "spaghetti" tunnels (carved where two
   noise fields are both near zero), steep entrance tunnels near the surface, a solid roof kept
   under water, beaches, deserts and tree trunks, and a rounded cave floor. Dry: no aquifers
5. **Ores and gravel** as noise blobs with ragged edges and per-ore depth ranges (coal, iron,
   gold, diamond)
6. **Biomes** from two slow climate fields (temperature, humidity) with jittered borders:
   plains, forest, birch forest, taiga, snowy tundra and desert, each with its own trees, ground
   cover, flowers and grass tint
7. **Vegetation**: oak, birch and spruce trees placed on a jittered grid, with a 3-block margin so
   canopies that cross a chunk border are generated identically on both sides; grass, ferns,
   flowers, cacti and dead bushes

Sea level is 62, filled with still source water. Each noise layer is decorrelated by a
`(seed, salt)` hash, since `stb_perlin`'s own seed parameter is weak.

### Disk Persistence: Region Files

Only chunks the player changed are saved; untouched chunks are regenerated from the seed, which
is faster than reading them and costs no disk space.

- **Codec.** A chunk's 65,536 block IDs are run-length encoded in Y → X → Z order (air and stone
  form long runs) into a self-checking blob: codec byte, CRC-32 of the payload, length. On
  seed 1337 the average edited chunk is **~2.5 KiB, 26× smaller** than raw. Decoding validates
  everything (lengths, run sums, every block ID against the registry) before writing a single
  block, so a corrupt blob can never produce an out-of-range block
- **Region files.** 32 × 32 chunks per file (`saves/region/r.<rx>.<rz>.cgr`): a 4 KiB header
  sector, a 1,024-entry offset table, then blobs aligned to 4 KiB sectors
- **Crash safety.** Writes are copy-on-write: a new blob goes to free sectors first and only then
  is its table entry updated, so a crash mid-write leaves the previous version intact. New region
  headers are written to a temp file and renamed into place
- **Bounded resources.** At most 16 region files open at once (LRU), and a set of regions known
  to exist on disk, so looking up a never-saved chunk costs no system call
- **Autosave** every 30 s, plus a save on unload and on exit. A save is a snapshot of the block
  array taken on the renderer thread, so the save worker never touches live chunks

Flags on each chunk keep the paths apart: `dirty` (needs a mesh rebuild), `modified` (differs
from the generator, sticky), `unsaved` (has edits not yet handed to the save path).

> Delete `saves/` after changing terrain generation, or old chunks will sit next to new terrain.

### Flood-Fill Lighting

Minecraft-style BFS propagation, with separate queues for propagation and removal:

- **Sky light** and **block light** packed into one byte: high nibble sky, low nibble block
- Sunlight propagates **downward without attenuation** in open columns, so vertical shafts stay
  full brightness; horizontal spread attenuates by one level per block
- Removal handles the hard case correctly: when a neighbour's level is ≥ the removed light, it's
  an independent source, so removal stops and re-propagation begins there instead
- New chunks are lit locally on the load worker, then stitched to their neighbours on commit by
  scanning only the shared borders
- **Smooth lighting:** each vertex averages the light of the 4 cells around it, so light fades
  across a face instead of stepping per block

Glowstone emits level 15. This is what drives the merge-key demonstration above.

### Ambient Occlusion

Per-vertex AO using the standard voxel method: each corner samples three neighbours in the
face plane:

```
ao = (side1 && side2) ? 0 : 3 - side1 - side2 - corner
```

Quads are **flipped** along the other diagonal when the AO gradient would otherwise produce the
classic anisotropy artifact. AO sampling reaches all 8 surrounding chunks (4 axial + 4 diagonal).

### Water Simulation

Cellular-automaton fluid on a **20 TPS fixed-step accumulator**, decoupled from frame rate:

- **Source**, **flowing** (levels 7 → 1, stored in the block ID) and **falling** water
- Two-phase tick: every dirty cell is evaluated against the pre-step world, then all writes are
  merged and applied, so update order can't bias the result
- Falling takes priority over spreading. Spreading flows toward the **nearest drop** found by a
  small BFS, and in every open direction when no drop is in reach, so water finds edges the way it
  should
- Two sources side by side over a floor create a third (infinite water)
- Water crosses chunk borders; unloaded neighbours act as walls until they stream in
- Long stalls are capped, so the world briefly runs slow instead of spiralling
- Rendered in a separate blended, distance-sorted pass with depth writes disabled

Sand and gravel fall on the same tick.

### Day / Night Cycle

- 10-minute cycle (`day_length` in `config.ini`) with a sky gradient, sunset glow, sun, moon and a star field that rotates with
  the sun
- Sky light is scaled in the shader (`u_skyFactor`), so dusk and night cost **zero relighting**
- `L` pauses the time of day

### Rendering Pipeline

```
1. Bind off-screen framebuffer, clear to horizon colour
2. Sky → sun → moon
3. Frustum cull    → Gribb/Hartmann plane extraction, per-chunk AABB fitted to the mesh's real height range
4. Opaque pass     → one draw call per visible chunk, nearest first so hidden pixels fail the depth test early
   ├── Vertex shader   → UBO-shared view/projection, unpack normal/AO/overlay bits
   └── Fragment shader → atlas sample, grass overlay blend, biome tint, face shading,
                          AO darkening curve, sky + block light, distance fog
5. Water pass      → alpha-blended, back-to-front, depth-write off
6. UI pass         → hotbar, inventory, crosshair (depth test off)
7. Blit framebuffer → screen, then ImGui debug overlay
```

**Distance fog** is cylindrical (horizontal distance only) and ends just inside the view
distance, so chunks streaming in at the edge are hidden. Vertices are packed to exactly
**32 bytes**: position, tile-local UV, two atlas tile indices, a bit-packed byte (face normal,
overlay flag, AO), a smoothed light byte, and an RGBA8 tint.

### UI System — Written From Scratch

The in-game interface is hand-built OpenGL. **Dear ImGui is used only for the developer debug
overlay and profiler**. None of the game UI touches it.

- **Hotbar** with selector cursor and live block icons
- **Full inventory screen:** click to pick up, click to place, drag item follows the cursor,
  slot-under-mouse hit testing, hover highlight, `Q` to drop
- **Icon rendering** from an icon atlas
- Orthographic projection, per-widget VAO/VBO/EBO, inventory persisted to disk between sessions

### Player Physics

Custom AABB collision, no physics library.

- **Axis-separated resolution: X → Y → Z**, which prevents corner-locking
- Epsilon-contracted sweeps so the player doesn't catch on exact block boundaries
- Gravity, jumping, terminal velocity, speed boost, and a fly mode toggled by double-tapping Space
- **DDA raycasting** for block targeting: exact integer grid traversal, no sampling error

### Data-Driven Block Registry

Block behaviour is data, not code. There is **no `switch` statement in the mesh builder**: it
all reads from `GetDef(type)`:

```cpp
struct BlockDef {
    const char* name;
    int         faces[6];       // atlas tile per face (±Y, ±X, ±Z)
    int         overlay;        // secondary layer (grass sides)
    glm::vec4   tint;           // colour multiplier
    uint16_t    flags;          // OPAQUE | SOLID | TRANSPARENT | TRANSLUCENT | CROSS | WATER
    float       hardness;
    bool        useOverlay;
    uint8_t     lightEmission;  // glowstone = 15
};
```

A `static_assert` keeps the table in sync with the `BlockType` enum, so adding a block without
defining it fails at compile time. **58 block types**: terrain and stone types, four ores, oak,
birch and spruce logs in three orientations each plus their leaves, desert and snow blocks,
flora rendered as crossed quads (grass, fern, dead bush, eight flowers, mushrooms, sapling),
glass, ice, glowstone, and 9 water states (source, 7 flowing levels, falling).

---

## Verification

Threading and memory safety are checked with sanitizers, **run by hand on Linux** (WSL, GCC),
by actually playing: chunk streaming load/unload/reload, block edits, the save path, water flowing
across chunk borders, ImGui and shutdown. They are not part of CI on purpose: the threaded paths
only run while someone flies around and edits the world, so a headless CI run would prove little.

| Tool | Result |
|---|---|
| **ThreadSanitizer** | **Zero data races, zero deadlocks** in engine code. Re-run after every threading change: the profiler's worker sample sinks, the thread bug fixes of the v1 review, and the `World` split (0 reports) |
| **AddressSanitizer + UBSan** | **Zero memory errors, zero undefined behaviour**, last re-run after the `Main` split |
| **Valgrind memcheck** | 0 errors, 0 leaks (earlier pass, before the v1 refactor) |

The only leak report is 240 bytes in 3 allocations inside the Mesa GL driver. Remaining TSan
lines are driver/X11 noise plus one accepted lock-order report (mesh workers read-lock neighbour
chunks in varying order, which cannot deadlock while there is a single writer). All are listed in
`tsan.supp` / `lsan.supp`.

To reproduce (Linux / WSL, from the repo root, then play and quit with `Esc`):

```bash
# ThreadSanitizer. report_destroy_locked=0 avoids a hang inside TSan itself at exit:
# glfwTerminate → XCloseDisplay destroys a locked mutex, and TSan's report of that deadlocks.
F="-fsanitize=thread"
cmake -S . -B build-tsan -G Ninja -DGLFW_BUILD_WAYLAND=OFF -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_CXX_FLAGS="$F" -DCMAKE_C_FLAGS="$F" -DCMAKE_EXE_LINKER_FLAGS="$F"
cmake --build build-tsan
TSAN_OPTIONS="suppressions=tsan.supp report_destroy_locked=0" ./build-tsan/CrabbyGL 2> tsan.log

# AddressSanitizer + UBSan
F="-fsanitize=address,undefined -fno-omit-frame-pointer"
cmake -S . -B build-asan -G Ninja -DGLFW_BUILD_WAYLAND=OFF -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS="$F" -DCMAKE_C_FLAGS="$F" -DCMAKE_EXE_LINKER_FLAGS="$F"
cmake --build build-asan
LSAN_OPTIONS="suppressions=lsan.supp" UBSAN_OPTIONS=print_stacktrace=1 ./build-asan/CrabbyGL
```

If TSan fails with "unexpected memory mapping", run `sudo sysctl vm.mmap_rnd_bits=28`.

The sanitizer pass also found and fixed real bugs: an ImGui/GLFW cross-thread race (ImGui input
now goes through an event queue drained by the renderer, and the ImGui GLFW backend was dropped),
an invalid key-range poll, and a crash when initialization failed before the renderer started.
The region store was developed against its own test harness (round trips, sector reuse, LRU
eviction, corrupt headers and entries, a writer killed mid-save 25 times, one writer with four
concurrent readers) under ASan, UBSan and TSan.

Sanitizers only see paths that were executed, so this is strong evidence, not proof.

### Continuous Integration

GitHub Actions (`.github/workflows/build.yml`) builds every push to `development` and `main`:

- **linux-gcc**: GCC 16 (official `gcc:16` container), CMake + Ninja, Release
- **web**: Emscripten 7.0.3, with the playable build (`index.html/.js/.wasm/.data`) kept as a
  download for 7 days

Both jobs configure with `-DCRABBY_WERROR=ON`, so any engine warning fails the build
(vendored code is excluded). CMake Release/RelWithDebInfo builds use LTO when the toolchain
supports it.

The MSVC build is checked locally.

---

## Technical Stack

| | |
|---|---|
| Language | C++23 (`std::expected`, `std::println`, `std::to_underlying`, `std::unreachable`, `std::format`) |
| Graphics API | OpenGL 3.3 Core (desktop), WebGL 2 (browser) |
| Math | GLM |
| Windowing | GLFW (3.4 via CMake FetchContent, prebuilt for MSVC, Emscripten's JS GLFW on web) |
| GL loader | glad (desktop only) |
| Image loading | stb_image |
| Noise | stb_perlin |
| Debug overlay | Dear ImGui *(debug + profiler only, game UI is from scratch)* |
| Build | Visual Studio 2026 solution (v145), CMake (GCC 16+ / MinGW / Emscripten) |
| CI | GitHub Actions: GCC 16 and Emscripten builds |

---

## Configuration

Startup settings live in `config.ini`, read once in `main()` before any thread starts. If the file
is missing, the game writes one with the defaults and a comment above every key (desktop only:
the browser build has no persistent file and always uses the defaults). There are no
command-line flags.

| Key | Default | Range | Meaning |
|---|---|---|---|
| `window_width` / `window_height` | 1600 / 900 | 320–7680 / 240–4320 | Window size in pixels |
| `vsync` | `false` | `true` / `false` | `false` leaves the frame rate uncapped, for profiling |
| `fov` | 80 | 30–110 | Vertical field of view in degrees |
| `mouse_sensitivity` | 0.2 | 0.01–2 | Degrees per pixel |
| `view_distance` | 0 | 0–48 | Chunks. `0` = build default (Release 16, Debug and web 8) |
| `load_workers` | 2 | 1–16 | Chunk load / generation threads |
| `mesh_workers` | 4 | 1–16 | Mesh building threads |
| `day_length` | 600 | 10–86400 | Seconds per full day/night cycle |

A bad line never stops the game: an unknown key or unparsable value logs a warning and keeps the
default, an out-of-range value is clamped, and `16abc` or `nan` are rejected rather than half
read. An existing file is never rewritten, so your edits and comments survive. `config.ini` is
per machine and not tracked in git.

---

## Building

Run the executable **from the repo root**: asset and save paths (`assets/`, `saves/`) are
relative to the working directory. Requires a GPU with OpenGL 3.3.

### Visual Studio (Windows)

1. Open `CrabbyGL.sln` in Visual Studio 2026 (toolset v145)
2. Configuration `Release`, platform `x64`
3. **Build → Build Solution** (`Ctrl+Shift+B`) and run from the repo root

### CMake + GCC (Linux / WSL / Windows MinGW)

GLFW 3.4 is fetched and built automatically (`-DCRABBY_SYSTEM_GLFW=ON` uses an installed one).

```bash
# Linux / WSL: sudo apt install libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl-dev
cmake -S . -B build -G Ninja          # add -DGLFW_BUILD_WAYLAND=OFF if Wayland dev packages are missing
cmake --build build
cmake --build build --target run      # runs with the repo root as cwd
```

On Windows use MSYS2 (UCRT64) with the same commands.

### Browser (Emscripten)

To just play it, open the [itch.io page](https://crabbyfeet.itch.io/crabbygl). To build it yourself:

```bash
source /path/to/emsdk/emsdk_env.sh
emcmake cmake -S . -B ~/build-web
cmake --build ~/build-web -j
python3 web/server.py ~/build-web     # then open http://localhost:8000
```

`web/server.py` sends the COOP/COEP headers that `SharedArrayBuffer` (and so pthreads) needs; a
plain static server will not work. Click the canvas to capture the mouse, `Esc` releases it.
Saves are not persisted in the browser yet.

---

## Controls

| Key | Action |
|---|---|
| `W` `A` `S` `D` | Move |
| `Space` | Jump / fly up |
| `Space` ×2 | Toggle fly mode |
| `Left Shift` | Fly down |
| `Left Ctrl` | Speed boost |
| `Left Click` | Break block |
| `Right Click` | Place block |
| `Middle Click` | Pick block into hotbar |
| `Scroll` | Cycle hotbar |
| `E` | Open / close inventory |
| `Q` | Remove held item |
| `C` *(hold)* | Zoom |
| `X` | Toggle spectator (no collision) |
| `F3` | Toggle debug window |
| `G` | Toggle chunk borders |
| `H` | Toggle ambient occlusion |
| `J` | Toggle wireframe |
| `F` | Toggle fog |
| `K` | Toggle profiler |
| `L` | Pause / resume time of day |
| `P` | Pause |
| `Esc` | Quit (desktop) / release mouse (browser) |

---

## Project Structure

```
CrabbyGL/
├── CMakeLists.txt                # GCC / MinGW / Emscripten build
├── CrabbyGL.sln                  # Visual Studio build
├── .github/workflows/build.yml   # CI: GCC 16 + Emscripten builds
├── tsan.supp  lsan.supp          # Sanitizer suppressions (driver noise)
├── web/                          # Browser build: shell.html (page + controls card), server.py (COOP/COEP local server)
├── docs/                         # README screenshots (kept out of assets/ so they don't ship in the web build)
├── src/
│   ├── Main.cpp                  # main(), Window: input wiring, frame order
│   ├── core/
│   │   ├── OpenGL_3D.cpp         # Window, renderer thread, input + UI event queue, web main loop
│   │   ├── Settings.cpp          # config.ini: parse, clamp, write defaults
│   │   └── Camera.cpp            # View matrix, mouse look
│   ├── game/
│   │   └── Game.cpp              # Simulation per frame: player, world tick, block edits, inventory
│   ├── world/
│   │   ├── World.cpp             # Chunk map, block access, streaming policy, chunk commit
│   │   ├── ChunkLoader.cpp       # Load worker pool: queue, staging, reservations
│   │   ├── MeshScheduler.cpp     # Mesh worker pool: jobs, neighbour pinning, staging
│   │   ├── ChunkStorage.cpp      # Save worker, autosave, saves in flight
│   │   ├── RegionStore.cpp       # Region files: sector allocation, copy-on-write, LRU handles
│   │   ├── ChunkCodec.cpp        # RLE + CRC-32 chunk blobs
│   │   ├── Chunk.cpp             # Block + light storage, per-chunk mutex
│   │   ├── ChunkMeshBuilder.cpp  # Binary greedy meshing, AO, smooth light, face culling
│   │   ├── LightingSystem.cpp    # Sky + block light BFS
│   │   ├── TerrainGen.cpp        # Splines, 3D density, caves, ores, biomes, trees
│   │   ├── DayNightCycle.cpp     # Time of day, sky colours, sky light factor
│   │   ├── BlockRegistry.cpp     # Block definition table
│   │   └── Raycast.cpp           # DDA voxel traversal
│   ├── physics/
│   │   └── WorldPhysics.cpp      # 20 TPS tick, water flow, gravity blocks
│   ├── player/
│   │   ├── Player.cpp            # AABB collision, movement
│   │   └── Inventory.cpp         # Slots, drag-and-drop, persistence
│   ├── rendering/
│   │   ├── Renderer.cpp          # Framebuffer, UBO, sky, sun/moon, crosshair, UI passes
│   │   ├── ChunkRenderer.cpp     # Per-chunk GPU meshes, atlas, frustum culling, draw
│   │   ├── ChunkMesh.cpp         # VAO/VBO management, attribute layout
│   │   ├── UIRenderer.cpp        # Hotbar, inventory, icons
│   │   ├── Sun.cpp               # Sun and moon billboards
│   │   └── Shader.cpp            # Compilation, uniform location caching
│   └── debug/
│       ├── Log.cpp               # Timestamped log to stderr + crabbygl.log
│       ├── DebugUI.cpp           # ImGui backend, F3 debug window
│       ├── FrameProfiler.cpp     # Frame/section/tick/GPU timing, K profiler panel
│       ├── Profiler.cpp          # Percentiles, worker sample sinks, GPU timer queries
│       └── ChunkDebug.cpp        # Chunk border overlay
├── assets/
│   ├── shaders/                  # 13 programs: chunk, sky, sun, UI, framebuffer, debug
│   └── textures/                 # Block atlas, UI sprites, icons
└── includes/                     # Headers, same layout (world/ChunkMap.h = shared map types,
                                  #   rendering/GL.h = desktop GL / WebGL 2 shim)
```

---

## Roadmap

### Done (v1)
- [x] Infinite chunk streaming with worker thread pools, nearest-first load, mesh and upload
- [x] **Binary greedy meshing** with AO-, light- and biome-aware merge keys
- [x] **BFS sky and block light propagation** with correct removal, smooth per-vertex lighting
- [x] Exposed-face culling with cross-chunk seam handling
- [x] Gribb/Hartmann frustum culling
- [x] Ambient occlusion with anisotropy quad flip
- [x] **Water simulation**: sources, flowing levels, falling water, drop-seeking spread, 20 TPS tick
- [x] AABB physics with axis-separated resolution, sand/gravel gravity
- [x] DDA raycasting for block targeting
- [x] Hand-built UI: hotbar, inventory, drag-and-drop
- [x] Data-driven block registry (58 types)
- [x] Texture atlas with per-face UV mapping, grass overlay blending, biome grass tint
- [x] **Day / night cycle**: sky gradient, sun, moon, stars, shader-side sky light
- [x] Distance fog, framebuffer pass
- [x] Cross-shaped flora and translucent block rendering
- [x] **Terrain generation**: splines, 3D density with overhangs, cheese + spaghetti caves, ores, gravel, six biomes, three tree species
- [x] **Region-file saves**: RLE + CRC-32 codec, copy-on-write sectors, autosave, snapshot save jobs
- [x] **In-engine profiler**: frame-time percentiles, per-section and per-tick CPU cost, pooled worker job stats, utilization, queue depths, GPU timer queries
- [x] Profiler-driven fixes: removed the mesh upload cap, stopped water waking on every chunk load (frame p99 30 → 16 ms at view 16)
- [x] **CMake build** (GCC / MinGW / Linux / WSL) alongside the Visual Studio solution
- [x] **Emscripten port**: playable in the browser via WebGL 2, workers as pthreads
- [x] **Sanitizer-verified threading**: TSan, ASan + UBSan and Valgrind clean

### v1 review and cleanup (done)
- [x] Code review cleanup: comments, typos, naming, dead code, one consistent comment style
- [x] Bug fixes: lighting after falling blocks and other physics edits, falling through floors on lag spikes, inventory file validation, faster shutdown, stale load jobs dropped, per-chunk write lock across lighting passes, GL objects freed while the context is still current
- [x] Runtime view distance slider, biome readout in the debug window, RAM usage in the profiler
- [x] C++23: `std::expected` loads, `std::println` logging, `std::to_underlying`, `std::unreachable`
- [x] One error-handling rule (init throws, `main()` reports) and a `Log` layer with a log file
- [x] Refactor: `World` split into ChunkLoader / MeshScheduler / ChunkStorage / ChunkRenderer, `Main` split into Game / Renderer / DebugUI / FrameProfiler
- [x] `config.ini` startup settings
- [x] CI: GCC 16 and Emscripten builds on every push

No new world features are planned for v1. Entities, mobs and gameplay are out of scope: CrabbyGL
is an engine / tech demo, not a game.

---

## Known Limitations & Future Work

These are improvements I know about but chose not to make, so the project could be finished. Some
came from what I learned while building it.

### Rendering
- **Back-face culling + separate cutout pass.** Solid greedy faces could be drawn with
  `GL_CULL_FACE` and a shader without `discard` (which keeps early depth testing on), with plants,
  leaves and glass in their own pass. This needs the greedy quad winding fixed first: ±Y and ±X
  faces are currently wound clockwise.
- **Smaller vertices.** Vertices are 32 bytes with world-space float positions, 6 per quad.
  Packing them into 16 bytes with chunk-local integer positions and one shared index buffer
  (4 vertices per quad) cuts vertex memory about 3×. It also avoids float precision loss far from
  the origin.
- **Texture array instead of an atlas.** A `GL_TEXTURE_2D_ARRAY` with `GL_REPEAT` would remove
  the `fract()` / `textureGrad()` tile math, and allow the full mipmap chain: the atlas stops at
  mip level 2 so tiles never bleed into each other, which leaves distant terrain shimmering.
- **Per-direction face ranges.** Greedy faces are already emitted grouped by direction. Recording
  each group's range and skipping the ones that face away from the camera would cut a large share
  of solid quads per draw.
- **Level of detail (LOD)** for distant terrain. The profiler shows rendering is GPU-bound and
  scales with the amount of geometry drawn.
- **UI batching.** The in-game UI uses several separate draw paths that could be batched into one
  buffer and one draw call.

### Threading
- **Mesh from a snapshot.** Mesh workers hold shared locks on 9 chunks for the whole mesh build.
  Copying the block and light data into a local buffer first would make locks short and remove
  the neighbour-pointer branching.
- **Lock-free renderer reads.** The renderer is the only writer, so its own block reads don't need
  the per-chunk shared lock.
- **Separate meshing and pinning state.** One map marks both "being meshed" and "pinned as a
  neighbour", so two neighbouring chunks never mesh at the same time.
- **Per-region locks in RegionStore.** One mutex covers every region file and is held during disk
  I/O, so loaders reading different regions wait on each other.

### World & Memory
- **Chunk sections.** Chunks store the full 16 × 256 × 16 column. Splitting it into 16³ sections
  and skipping uniform ones (all air, all stone) would save memory and meshing time.
- **Consistent memory order.** `lightMap` (x-y-z) and `blocks` (y-x-z) use different layouts,
  which costs cache misses in the mesher.
- **Faster water.** Each water read does a hash lookup and takes a lock, and dirty cells live in
  `unordered_set`s. Caching the chunk pointer and using per-chunk bitsets would speed up large
  flows.
- **Terrain noise.** All octaves of a layer share one offset, and `stb_perlin` repeats every 256
  lattice cells, so the fine detail layer repeats about every 16,000 blocks.

### Saving
- **Retry failed saves.** A chunk's `unsaved` flag is cleared when its snapshot is queued, before
  the write is confirmed, so a failed write (for example, a full disk) is only logged and the
  change is lost.
- **Durability.** Region writes use the safe order (write the new copy, then switch the pointer),
  which survives a program crash. They use `flush()`, not `fsync`, so they are not guaranteed to
  survive a power loss.
- **World seed and time of day aren't saved.** The seed is fixed at 1337 in `World`'s
  constructor, so every world is the same map. The time of day restarts on each launch.
  Both belong in a small world metadata file next to the regions.

### Tooling
- **Benchmark mode.** A scripted flight path with a fixed seed and duration, writing frame-time
  percentiles to a CSV file, so changes can be compared run to run.
- **Unit tests.** Chunk codec and region round-trips, mesher output, lighting, and terrain
  determinism.
- **Per-tick physics timing.** The profiler records the average cost of the ticks in a frame, not
  each tick separately.

---

## References

Resources I learned from and used while implementing the systems in this project:

| Topic | Resource |
|---|---|
| OpenGL | [LearnOpenGL](https://learnopengl.com/) |
| Lighting (flood fill) | [Fast flood fill lighting in a blocky voxel game](https://www.reddit.com/r/gamedev/comments/2iru8i/fast_flood_fill_lighting_in_a_blocky_voxel_game/) (r/gamedev) |
| Ambient occlusion | [Ambient occlusion for Minecraft-like worlds](https://0fps.net/2013/07/03/ambient-occlusion-for-minecraft-like-worlds/) (0fps) |
| Binary greedy meshing | [Binary greedy meshing](https://www.youtube.com/watch?v=qnGoGq7DWMc) (YouTube) |
| Terrain generation | [Talk on YouTube](https://www.youtube.com/watch?v=ob3VwY4JyzE): Henrik Kniberg (Mojang) explains how Minecraft terrain works at a high level |
| Noise and terrain | [Making maps with noise functions](https://www.redblobgames.com/maps/terrain-from-noise/) (Red Blob Games) |

---

## Why build this?

Minecraft's rendering and world management look simple on the surface but hide a lot of depth:
chunk threading, seam culling, ambient occlusion, staged handoff between workers and the
renderer, flood-fill lighting, fluid simulation, DDA traversal, noise-based terrain, crash-safe
saves. Building it from scratch forces you to actually understand each system instead of calling
an API that hides it.

Every system here is implemented from the ground up, with no engine or abstraction layer
between the code and the GPU.

Built as a hobby project.

---

*Inspired by Minecraft (Mojang). Not affiliated with or endorsed by Mojang or Microsoft.*
