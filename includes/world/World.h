/* World: owns every loaded chunk and the worker pools that fill and mesh them.
 *
 * Threads (names used in comments across world/):
 *   -main thread : GLFW events only(OpenGL_3D).Constructs World, then never touches it
 *   -renderer thread : owns World.The only thread that changes the chunk map, and the only writer to committed chunks
 *   -load workers : build a private Chunk(disk or TerrainGen + local light), hand it over via m_generatedChunkStaging
 *   -mesh workers : shared - lock a chunk + its 8 neighbors, build vertices, hand them over via m_meshStaging
 *   -save worker : writes block snapshots to region files, never sees a Chunk
 * In older comments "main thread" means the renderer thread.
 */
#pragma once
#include <glm/glm.hpp>

#include "rendering/ChunkMesh.h"
#include "physics/WorldPhysics.h"
#include "world/LightingSystem.h"
#include "world/TerrainGen.h"
#include "world/RegionStore.h"
#include "world/Chunk.h"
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

struct IVec2Hash
{
    size_t operator()(const glm::ivec2& v) const noexcept
    {
        // Murmur3 — breaks clustering on grid coords
        // XOR-shift + multiply scrambles bit patterns from axis-aligned sequences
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

struct Frustum
{
    std::array<glm::vec4, 6> planes {};

    void Extract(const glm::mat4& vp);
    bool ContainsAABB(const glm::vec3& min, const glm::vec3& max) const;
};

struct MeshJob
{ 
    glm::ivec2 coord;
    Chunk* chunk;

    // Pointers for chunks neighboring the current chunk
    // Captured on the renderer thread, so the worker never touches the chunk map
    Chunk* nPX = nullptr;       // +X neighbor
    Chunk* nNX = nullptr;       // -X neighbor
    Chunk* nPZ = nullptr;       // +Z neighbor
    Chunk* nNZ = nullptr;       // -Z neighbor

    Chunk* nPX_PZ = nullptr;    // (+X, +Z) neighbor
    Chunk* nPX_NZ = nullptr;    // (+X, -Z) neighbor
    Chunk* nNX_PZ = nullptr;    // (-X, +Z) neighbor
    Chunk* nNX_NZ = nullptr;    // (-X, -Z) neighbor
};

class World
{
public:
    World(); // Constructor
    ~World(); // Destructor

	// Non-copyable, non-movable as it manages worker threads and has unique ownership of chunks
	World(const World&) = delete;
	World(World&&) = delete;
	World& operator=(const World&) = delete;
	World& operator=(World&&) = delete;

    // Unload chunks
    void UnloadChunks();

    // Load shader and texture file
    void SetChunkShader(Shader& shader);
    void LoadAtlasTexture(const char* path);

    [[nodiscard]] int LoadWorkerCount() const noexcept { return static_cast<int>(m_chunkLoadWorkers.size()); }
    [[nodiscard]] int MeshWorkerCount() const noexcept { return static_cast<int>(m_meshWorkers.size()); }

    // Block access & chunk coord functions
    [[nodiscard]] BlockType GetBlock(int worldX, int worldY, int worldZ) const;
    void SetBlock(int worldX, int worldY, int worldZ, BlockType type);
    [[nodiscard]] static glm::ivec2 ChunkCoord(float worldX, float worldZ);                 // float positions (player)
    [[nodiscard]] static glm::ivec3 ChunkLocalCoord(int worldX, int worldY, int worldZ);

    // Integer block coords -> chunk coord. Arithmetic >> is floor division for negatives too
    // (C++20 fixes two's complement), so -1 -> -1, not 0. Exact, and no int->float->floor->int
    // round trip on every block lookup (the hottest path: lighting BFS, physics)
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

    // Every AUTOSAVE_INTERVAL, queue a save for every chunk with unsaved edits (render thread)
    void AutosaveTick();

    // 1) Generate and unload chunks by sending jobs to chunk job threads
    void UpdateChunkStreaming(const glm::vec3& playerPos);

	// 2) Move the loaded chunks from staging region to core chunk data & mark the chunks "dirty" for meshing
    void CommitGeneratedChunks();

	// 3) Generate meshes (by mesh job threads), stage, push to local and upload to GPU
    void SyncRenderer();

	// 4) Draw all generated meshes - final call
    void DrawAll(const glm::mat4& proj, const glm::mat4& view);

    // Fog radius must be equal to view radius, this is because the renderer reads it every frame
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
    
    // Snapshot of work waiting to be done
    struct QueueDepths { int load = 0, mesh = 0, meshStaged = 0, save = 0; };
    [[nodiscard]] QueueDepths GetQueueDepths();

    // Memory held by engine, to tell chunk growth from mesh growth from a leak. Renderer thread only
    struct MemoryStats
    { 
        size_t chunks = 0;
        size_t chunkBytes = 0;
        size_t meshBytes = 0;
    };
    [[nodiscard]] MemoryStats GetMemoryStats() const;

private:
    // Core chunk data. Renderer thread only
    std::unordered_map<glm::ivec2, std::unique_ptr<Chunk>, IVec2Hash> m_chunks;

    // Global world variables - meshes for all loaded chunks, chunk shader and atlas texture index
	// Each chunk (chunk coord) has a corresponding chunk mesh
    std::unordered_map<glm::ivec2, ChunkMesh, IVec2Hash> m_chunkMeshes;
    std::unordered_map<glm::ivec2, ChunkMesh, IVec2Hash> m_waterMeshes;
    std::vector<std::pair<float, const ChunkMesh*>> m_waterDrawList;
    Shader* m_chunkShader = nullptr;
    unsigned int m_atlasTexture = 0;

	// Frustum planes for Frustum Culling
	Frustum m_frustum;

    // World physics and lighting system manager
    WorldPhysics m_worldPhysics;
    LightingSystem m_lightingSystem;
    const TerrainGen m_terrainGen;

	// World-player variables
    // Chunk load and unload distance
#if !defined(__EMSCRIPTEN__) && defined(NDEBUG)   // Native Release
    int m_viewDist = 16;
    int m_unloadDist = 18;
    static constexpr int UNLOAD_GAP = 2;          // Hysteresis: prevents edge chunk thrashing
    static constexpr int MAX_VIEW_DIST = 48;
#else                                             // Debug or Web (Emscripten)
    int m_viewDist = 8;
    int m_unloadDist = 12;
    static constexpr int UNLOAD_GAP = 4;
    static constexpr int MAX_VIEW_DIST = 12;
#endif
    glm::vec3 m_playerPos;
    glm::ivec2 m_playerChunk;
    glm::ivec2 m_lastPlayerChunk = { INT_MAX, INT_MAX };	// Previous frame player chunk pos

	// Global atomic shutdown flag for workers to exit
    std::atomic<bool> m_shutdown{ false };

    // Mark the adjacent chunk dirty if the world coord passed is at a chunk boundary
    void MarkAdjacentChunksDirty(int wx, int wy, int wz);

    // Disk IO
    [[nodiscard]] bool LoadChunkFromDisk(Chunk& chunk, glm::ivec2 coord);

    // -------- Load workers --------
    // Chunk Job queue: main thread pushes coords to load, workers pop the front.
    // A deque, not a queue: the renderer drops out-of-view coords and re-sorts it when the player changes chunk
    std::deque<glm::ivec2> m_chunkLoadJobQueue;
    std::mutex m_chunkLoadJobMutex;
    std::condition_variable m_chunkLoadJobCV;

    // Staging: workers push loaded chunks, main promotes
    std::unordered_map<glm::ivec2, std::unique_ptr<Chunk>, IVec2Hash> m_generatedChunkStaging;
    std::mutex m_generatedChunkStagingMutex;

	// Prevents duplicate load scheduling: main thread only
    std::unordered_set<glm::ivec2, IVec2Hash> m_chunkLoadReservations;

	// Chunk workers
    std::vector<std::thread> m_chunkLoadWorkers;
    void ChunkLoadWorkerLoop();

	// Called by worker thread to fill chunk - fetch from disk or generate terrain (if new chunk)
    [[nodiscard]] bool FillChunk(Chunk& chunk, glm::ivec2 coord);

    // -------- Mesh workers --------
    // Mesh Job queue: main thread pushes "dirty" chunks to mesh, workers pop
    std::queue<MeshJob> m_meshJobQueue;
    std::mutex m_meshJobMutex;
    std::condition_variable m_meshJobCV;

    // Staging: workers push generated meshes, main promotes
    std::unordered_map<glm::ivec2, std::vector<Vertex>, IVec2Hash> m_meshStaging;
    std::unordered_map<glm::ivec2, std::vector<Vertex>, IVec2Hash> m_waterMeshStaging;
    std::mutex m_meshStagingMutex;

	// List of chunks to not unload while being meshed
    std::unordered_map<glm::ivec2, int, IVec2Hash> m_chunkMeshUsageGuards;
    std::mutex m_chunkMeshUsageGuardMutex;

    // Mesh workers
    std::vector<std::thread> m_meshWorkers;
    void MeshWorkerLoop();

    // -------- Save worker --------
    // Region files under saves/region, written by the save worker (and by UnloadChunks at shutdown,
    // after the workers are joined); read by load workers. Its own mutex makes that safe
    RegionStore m_regions{ "saves/region" };

    // A save job is a snapshot of the blocks, not the chunk: the chunk can stay in the map
    // (autosave) or be destroyed right away (unload) while the worker encodes the copy
    struct SaveJob
    {
        glm::ivec2 coord;
        std::unique_ptr<BlockArray> blocks;     // heap: 64 KiB, never on a stack
    };
    std::queue<SaveJob> m_chunkSaveQueue;

    std::mutex m_chunkSaveMutex;
    std::condition_variable m_chunkSaveCV;

    // A chunk can have multiple snapshots queued for saving to disk. The first save finishing must not
    // make the coordinate available when a second snapshot is queued during unloading. Check for 0 if when
    // loading a chunk because the loaded chunk must have the saves of the two snapshots previously queued.
    std::unordered_map<glm::ivec2, int, IVec2Hash> m_savesInFlight;

    // Render thread only: snapshot + clear unsaved + enqueue
    void QueueSave(Chunk& chunk);

    // Encode + store. Save worker, or the render thread at shutdown after workers are joined
    bool WriteBlocks(glm::ivec2 coord, const BlockArray& blocks);

    // Autosave: renderer thread only
    static constexpr std::chrono::seconds AUTOSAVE_INTERVAL{ 30 };
    std::chrono::steady_clock::time_point m_lastAutosave = std::chrono::steady_clock::now();

	// Use a single thread for saving chunks to disk
    std::thread m_chunkSaveWorker;
    void SaveWorkerLoop();

    // For profiling
    std::array<SampleSink, std::to_underlying(Job::Count)> m_jobSinks;
};
