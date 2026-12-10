/* World: owns every loaded chunk and the worker pools that fill and mesh them.
 *
 * Threads (names used in comments across world/):
 *   -main thread : GLFW events only (OpenGL_3D). Constructs World, then never touches it
 *   -renderer thread : owns World. The only thread that changes the chunk map, and the only writer to committed chunks
 *   -load workers : build a private Chunk(disk or TerrainGen + local light), hand it over via m_generatedChunkStaging
 *   -mesh workers : shared - lock a chunk + its 8 neighbors, build vertices, hand them over via m_meshStaging
 *   -save worker : writes block snapshots to region files, never sees a Chunk
 * In older comments "main thread" means the renderer thread.
 */
#pragma once
#include <glm/glm.hpp>

#include "rendering/ChunkRenderer.h"

#include "physics/WorldPhysics.h"

#include "world/LightingSystem.h"
#include "world/TerrainGen.h"
#include "world/Chunk.h"
#include "world/ChunkMap.h"
#include "world/MeshScheduler.h"
#include "world/ChunkStorage.h"
#include "world/ChunkLoader.h"

#include "debug/Profiler.h"

#include <cmath>
#include <array>
#include <queue>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <filesystem>
#include <algorithm>
#include <fstream>
#include <mutex>
#include <thread>
#include <chrono>
#include <atomic>
#include <shared_mutex>
#include <condition_variable>
#include <optional>
#include <utility>

class Shader;

class Chunk;
struct RaycastHit;

enum class BlockType : uint8_t;

class World
{
public:
    World(); // constructor
    ~World(); // destructor

    // Non-copyable, non-movable as it manages worker threads and has unique ownership of chunks.
    World(const World&) = delete;
    World(World&&) = delete;
    World& operator=(const World&) = delete;
    World& operator=(World&&) = delete;

    // Unload chunks
    void UnloadChunks();

    // Load shader and texture file
    void SetChunkShader(Shader& shader);
    void LoadAtlasTexture(const char* path);

    [[nodiscard]] int LoadWorkerCount() const noexcept { return m_loader.WorkerCount(); }
    [[nodiscard]] int MeshWorkerCount() const noexcept { return m_meshScheduler.WorkerCount(); }

    // Block access & chunk coord functions.
    [[nodiscard]] BlockType GetBlock(int worldX, int worldY, int worldZ) const;
    void SetBlock(int worldX, int worldY, int worldZ, BlockType type);
    [[nodiscard]] static glm::ivec2 ChunkCoord(float worldX, float worldZ);                 // float positions (player)
    [[nodiscard]] static glm::ivec3 ChunkLocalCoord(int worldX, int worldY, int worldZ);

    // Integer block coords -> chunk coord. Arithmetic >> is floor division for negatives too
    // (C++20 fixes two's complement), so -1 -> -1, not 0. Exact, and no int->float->floor->int
    // round trip on every block lookup (the hottest path: lighting BFS, physics).
    [[nodiscard]] static constexpr glm::ivec2 ChunkOf(int worldX, int worldZ) noexcept { return { worldX >> 4, worldZ >> 4 }; }
    static_assert(CX == 16 && CZ == 16, "ChunkOf/ChunkLocalCoord shift and mask assume 16-wide chunks");

    [[nodiscard]] bool IsSolid(int worldX, int worldY, int worldZ) const;

    // Player interaction
    [[nodiscard]] bool PlaceBlock(const RaycastHit& hit, BlockType type);
    [[nodiscard]] bool BreakBlock(const RaycastHit& hit);

    // Chunk access
    [[nodiscard]] Chunk* GetChunk(int worldX, int worldZ);
    [[nodiscard]] const Chunk* GetChunk(int worldX, int worldZ) const;

    [[nodiscard]] WorldPhysics& GetWorldPhysics() noexcept { return m_worldPhysics; }
    [[nodiscard]] LightingSystem& GetLightingSystem() noexcept { return m_lightingSystem; }
    [[nodiscard]] const TerrainGen& GetTerrainGen() const noexcept { return m_terrainGen; }

    // Every AUTOSAVE_INTERVAL, queue a save for every chunk with unsaved edits (render thread).
    void AutosaveTick();

    // 1) Generate and unload chunks by sending jobs to chunk job threads.
    void UpdateChunkStreaming(const glm::vec3& playerPos);

    // 2) Move the loaded chunks from staging region to core chunk data & mark the chunks "dirty" for meshing.
    void CommitGeneratedChunks();

    // 3) Generate meshes (by mesh job threads), stage, push to local and upload to GPU.
    void SyncRenderer();

    // 4) Draw all generated meshes - final call.
    void DrawAll(const glm::mat4& proj, const glm::mat4& view);

    // Fog radius must be equal to view radius, this is because the renderer reads it every frame.
    [[nodiscard]] int GetViewDist() const noexcept { return m_viewDist; }

    // Renderer thread only (debug slider)
    void SetViewDistance(int chunks);
    static constexpr int MIN_VIEW_DIST = 2;
    [[nodiscard]] static constexpr int MaxViewDist() noexcept { return MAX_VIEW_DIST; }

    // Worker thread loops
    void StartChunkLoadWorkers(int count);
    void StartMeshWorkers(int count = 2);
    void StopAllWorkers();

    SampleSink& JobSink(Job j) { return m_jobSinks[std::to_underlying(j)]; }

    // Snapshot of work waiting to be done.
    struct QueueDepths { int load = 0, mesh = 0, meshStaged = 0, save = 0; };
    [[nodiscard]] QueueDepths GetQueueDepths();

    // Memory held by engine, to tell chunk growth from mesh growth from a leak. Renderer thread only.
    struct MemoryStats
    {
        size_t chunks = 0;
        size_t chunkBytes = 0;
        size_t meshBytes = 0;
    };
    [[nodiscard]] MemoryStats GetMemoryStats() const;

private:
    // Core chunk data. Renderer thread only.
    ChunkMap m_chunks;

    // Declared before m_meshScheduler, m_storageHandler and m_loader: they keep a reference to their sink.
    std::array<SampleSink, std::to_underlying(Job::Count)> m_jobSinks;

    // Global world variables - meshes for all loaded chunks, chunk shader and atlas texture index.
    ChunkRenderer m_chunkRenderer;

    // Mesh workers
    MeshScheduler m_meshScheduler{ JobSink(Job::Mesh) };

    // Save worker + disk IO
    ChunkStorage m_storageHandler{ "saves/region", JobSink(Job::DiskSave) };

    // World physics and lighting system manager.
    WorldPhysics m_worldPhysics;
    LightingSystem m_lightingSystem;
    const TerrainGen m_terrainGen;

    // Load workers. Declared after m_terrainGen and m_storageHandler: it keeps a reference to both.
    ChunkLoader m_loader{ m_terrainGen, m_storageHandler, JobSink(Job::Terrain), JobSink(Job::DiskLoad), JobSink(Job::Light) };

    // World-player variables
    // Chunk load and unload distance
#if !defined(__EMSCRIPTEN__) && defined(NDEBUG)   // native Release
    int m_viewDist = 16;
    int m_unloadDist = 18;
    static constexpr int UNLOAD_GAP = 2;          // hysteresis: prevents edge chunk thrashing
    static constexpr int MAX_VIEW_DIST = 48;
#else                                             // debug or Web (Emscripten)
    int m_viewDist = 8;
    int m_unloadDist = 12;
    static constexpr int UNLOAD_GAP = 4;
    static constexpr int MAX_VIEW_DIST = 12;
#endif

    glm::vec3 m_playerPos;
    glm::ivec2 m_playerChunk;
    glm::ivec2 m_lastPlayerChunk = { INT_MAX, INT_MAX };	// previous frame player chunk pos
    bool m_unloadDeferred = false;                          // an unload was skipped (chunk pinned by a mesh job), retry next pass

    // Mark the adjacent chunk dirty if the world coord passed is at a chunk boundary.
    void MarkAdjacentChunksDirty(int wx, int wy, int wz);
};
