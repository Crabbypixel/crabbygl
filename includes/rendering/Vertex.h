// Vertex: 32-byte chunk vertex shared between the mesher (ChunkMeshBuilder) and GPU layout (ChunkMesh).
#pragma once

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <cstdint>

// Tightly packed 32-byte layout (matches a single 32-byte GPU cache line / half a 64-byte CPU cache line).
//
// Byte Layout:
//   [00..11] pos         (12B) : World-space position
//   [12..19] baseUV       (8B) : Greedy-mesh texture coordinates
//   [20]     tileBase     (1B) : Base texture atlas index
//   [21]     tileOverlay  (1B) : Overlay texture atlas index
//   [22]     packed       (1B) : [0..2] face normal | [3] overlay flag | [4..5] AO | [6..7] unused
//   [23]     lightValue   (1B) : Smoothed lighting ((sky << 4) | block)
//   [24..27] tint         (4B) : RGBA8 tint color (R in lowest byte)
//   [28..31] _padding2    (4B) : Explicit padding to align struct size to 32 bytes
//
// Future Optimization (16-byte uvec4 vertex — halves VRAM & vertex bandwidth):
//   Since all fields are small bounded integers, the entire vertex can be bit-packed into four
//   uint32_t words and fetched in the vertex shader as a single uvec4 (passing chunk world origin
//   per draw call via uniform, which also eliminates float jitter far from the world origin):
//     - posFlags  (32b): x 5 [0..4] | y 9 [5..13] | z 5 [14..18] | normal 3 [19..21] | overlay 1 [22] | ao 2 [23..24] | cutout 1 [25] | unused 6 [26..31]
//     - uv        (32b): u 9 [0..8] | v 9 [9..17] | unused 14 [18..31]  (greedy quad spans up to 256 blocks)
//     - tileLight (32b): tileBase 8 [0..7] | tileOverlay 8 [8..15] | light 8 [16..23] | unused 8 [24..31]
//     - tint      (32b): RGBA8
struct Vertex
{
    glm::vec3 pos;          // World-space vertex position
    glm::vec2 baseUV;       // Greedy-mesh UV coordinates

    uint8_t   tileBase;     // Base texture atlas tile index
    uint8_t   tileOverlay;  // Overlay texture atlas tile index
    uint8_t   packed;       // [0..2] normal | [3] overlay flag | [4..5] AO | [6..7] unused
    uint8_t   lightValue;   // Per-vertex smoothed light: (sky << 4) | block
    uint32_t  tint;         // RGBA8 tint color

    uint32_t  _padding2 = 0;
};

static_assert(sizeof(Vertex) == 32, "ChunkMesh attribute offsets and GPU upload assume a 32-byte Vertex");
