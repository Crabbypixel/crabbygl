// Vertex: the 32-byte chunk vertex, shared by the mesher (ChunkMeshBuilder) and the GPU layout (ChunkMesh).
#pragma once

#include <glm/glm.hpp>
#include <cstdint>

// Exactly 32 bytes per vertex, tightly packed for optimal GPU upload and cache performance.
struct Vertex
{
    glm::vec3 pos;          // world-space vertex position
    glm::vec2 baseUV;       // greedy-mesh UV coordinates

    uint8_t   tileBase;     // atlas tile for base texture
    uint8_t   tileOverlay;  // atlas tile for overlay texture
    uint8_t   packed;       // [0-2] normal, [3] overlay, [4-5] AO, [6-7] unused
    uint8_t   lightValue;   // per-vertex smoothed sky << 4 | block light
    uint32_t  tint;         // RGBA8 tint color

    uint32_t  _padding2 = 0;
};

static_assert(sizeof(Vertex) == 32, "ChunkMesh attribute offsets and the GPU upload assume 32-byte vertices");