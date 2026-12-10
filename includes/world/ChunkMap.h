// Types shared by World and the classes it owns (MeshScheduler, ChunkStorage, ChunkRenderer).
#pragma once
#include "world/Chunk.h"
#include "rendering/Vertex.h"

#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

struct IVec2Hash
{
    size_t operator()(const glm::ivec2& v) const noexcept
    {
        // boost hash_combine + Murmur3 fmix: breaks clustering on grid coords.
        // XOR-shift + multiply scrambles bit patterns from axis-aligned sequences.
        size_t h = (size_t)(uint32_t)v.x;
        h ^= (size_t)(uint32_t)v.y + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= h >> 16;
        h *= 0x85ebca6bu;
        h ^= h >> 13;
        h *= 0xc2b2ae35u;
        h ^= h >> 16;
        return h;
    }
};

// Every committed chunk, by chunk coord. Owned by World, renderer thread only.
using ChunkMap = std::unordered_map<glm::ivec2, std::unique_ptr<Chunk>, IVec2Hash>;

// Built vertices per chunk coord, nearest chunk first: MeshScheduler::Drain fills it, ChunkRenderer::Upload consumes it.
using MeshUploads = std::vector<std::pair<glm::ivec2, std::vector<Vertex>>>;

inline constexpr glm::ivec2 NEIGHBOR_OFFSETS[] =
{
    { 1,  0 },
    {-1,  0 },
    { 0,  1 },
    { 0, -1 },

    { 1,  1 },
    { 1, -1 },
    {-1,  1 },
    {-1, -1 }
};
