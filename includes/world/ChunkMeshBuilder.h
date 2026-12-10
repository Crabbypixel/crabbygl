// ChunkMeshBuilder: turns a chunk (plus its 8 neighbors, for culling, AO and light at the borders)
// into vertices. Opaque faces use binary greedy meshing; translucent, cross and water faces are emitted
// per face. Runs on mesh workers under shared chunk locks.
#pragma once
#include <glm/glm.hpp>

#include "world/BlockRegistry.h"

#include <vector>

class Chunk;
class ChunkMesh;
struct Vertex;
struct FaceCell;

class ChunkMeshBuilder
{
public:
    ChunkMeshBuilder() = default;

    // Non-copyable, non-movable.
	ChunkMeshBuilder(const ChunkMeshBuilder&) = delete;
	ChunkMeshBuilder(ChunkMeshBuilder&&) = delete;
	ChunkMeshBuilder& operator=(const ChunkMeshBuilder&) = delete;
	ChunkMeshBuilder& operator=(ChunkMeshBuilder&&) = delete;

    // Builds mesh for chunk, queries world for cross-chunk neighbors.
    // The pointers point to neighboring chunks, caching for performance (no need of map lookups).
    static void Build(
        const Chunk& chunk,
        const Chunk* nPX, const Chunk* nNX,
        const Chunk* nPZ, const Chunk* nNZ,
        const Chunk* nPX_PZ, const Chunk* nPX_NZ,
        const Chunk* nNX_PZ, const Chunk* nNX_NZ,
        std::vector<Vertex>& outVertices,
        std::vector<Vertex>& waterVertices
    );

private:
    enum Face
    {
        Top = 0,
        Bottom = 1,
        PosX = 2,
        NegX = 3,
        PosZ = 4,
        NegZ = 5
    };
    using GridArray = std::array<std::array<FaceCell, CX>, CY>;     // for heap-allocating the 2D grid array

    static void AddTranslucentFace(
        std::vector<Vertex>& verts,
        const glm::ivec3& worldPos,
        const glm::ivec3& chunkLocalPos,
        int face,
        BlockType type,
        const Chunk& chunk,
        const Chunk* nPX, const Chunk* nNX,
        const Chunk* nPZ, const Chunk* nNZ,
        const Chunk* nPX_PZ, const Chunk* nPX_NZ,
        const Chunk* nNX_PZ, const Chunk* nNX_NZ
    );

    static void EmitCross(
        std::vector<Vertex>& verts,
        const glm::ivec3& worldPos,
        uint8_t lightValue,
        BlockType type,
        uint8_t biome
    );

    static void EmitGreedyQuad(
        int face, int layer,
        int row0, int col0, int H, int W,
        const GridArray& grid,
        int chunkWX, int chunkWZ,
        std::vector<Vertex>& out);

    static void BuildLayer(
        const Chunk& chunk,
        const Chunk* nPX, const Chunk* nNX,
        const Chunk* nPZ, const Chunk* nNZ,
        const Chunk* nPX_PZ, const Chunk* nPX_NZ,
        const Chunk* nNX_PZ, const Chunk* nNX_NZ,
        int face, int layer, int chunkWX, int chunkWZ,
        std::vector<Vertex>& out
    );
};