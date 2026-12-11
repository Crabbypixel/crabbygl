// MeshScheduler: the mesh worker pool. The renderer thread hands it dirty chunks (Schedule) and takes
// finished vertices back (Drain); workers build them with ChunkMeshBuilder in between.
//
// Thread protocol:
//   - Schedule pins a chunk + its 8 neighbors in m_chunkMeshUsageGuards before queueing the job,
//     and the worker unpins them only after its vertices are staged. World never unloads a pinned
//     chunk (IsPinned), so the Chunk* in a MeshJob stays valid while a worker reads it
//   - Workers never touch the chunk map: neighbor pointers are captured on the renderer thread
//   - Lock order inside Schedule: job mutex, then guard mutex. Workers take one mutex at a time
#pragma once
#include "rendering/Vertex.h"
#include "world/ChunkMap.h"			// IVec2Hash, ChunkMap, MeshUploads, NEIGHBOR_OFFSETS
#include "debug/Profiler.h"

#include <glm/glm.hpp>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>
#include <vector>

struct MeshJob
{
	glm::ivec2 coord;
    Chunk* chunk;

    // Pointers for chunks neighboring the current chunk.
    // Captured on the renderer thread, so the worker never touches the chunk map.
    Chunk* nPX = nullptr;       // +X neighbor
    Chunk* nNX = nullptr;       // -X neighbor
    Chunk* nPZ = nullptr;       // +Z neighbor
    Chunk* nNZ = nullptr;       // -Z neighbor

    Chunk* nPX_PZ = nullptr;    // (+X, +Z) neighbor
    Chunk* nPX_NZ = nullptr;    // (+X, -Z) neighbor
    Chunk* nNX_PZ = nullptr;    // (-X, +Z) neighbor
    Chunk* nNX_NZ = nullptr;    // (-X, -Z) neighbor
};

class MeshScheduler
{
public:
    explicit MeshScheduler(SampleSink& meshSink) : m_meshSink(meshSink) {}
    ~MeshScheduler();           // stops + joins if World didn't (exception path)

    MeshScheduler(const MeshScheduler&) = delete;
    MeshScheduler& operator=(const MeshScheduler&) = delete;

    void Start(int count);
    void RequestStop();         // wake every worker; each exits without finishing queued jobs
    void Join();

    [[nodiscard]] int WorkerCount() const noexcept { return static_cast<int>(m_meshWorkers.size()); }

    // Queue every dirty, unpinned chunk nearest-first and clear its dirty flag.
    void Schedule(ChunkMap& chunks, glm::ivec2 playerChunk);

    // Move everything staged so far into out, nearest-first.
    void Drain(glm::ivec2 playerChunk, MeshUploads& opaqueOut, MeshUploads& waterOut);

    // A pinned chunk is being read by a worker: World must not unload it yet.
    [[nodiscard]] bool IsPinned(glm::ivec2 coord);

    // For profiler
    [[nodiscard]] int QueuedJobs();
    [[nodiscard]] int StagedMeshes();

private:
    // -------- Mesh workers --------
    // Mesh Job queue: main thread pushes "dirty" chunks to mesh, workers pop.
    std::queue<MeshJob> m_meshJobQueue;
    std::mutex m_meshJobMutex;
    std::condition_variable m_meshJobCV;

    // Staging: workers push generated meshes, main promotes.
    std::unordered_map<glm::ivec2, std::vector<Vertex>, IVec2Hash> m_meshStaging;
    std::unordered_map<glm::ivec2, std::vector<Vertex>, IVec2Hash> m_waterMeshStaging;
    std::mutex m_meshStagingMutex;

    // List of chunks to not unload while being meshed.
    std::unordered_map<glm::ivec2, int, IVec2Hash> m_chunkMeshUsageGuards;
    std::mutex m_chunkMeshUsageGuardMutex;

    // Global atomic shutdown flag for workers to exit.
    // Set under m_meshJobMutex, so a worker can't miss it between its check and its wait.
    std::atomic<bool> m_shutdown{ false };

    // Mesh workers
    std::vector<std::thread> m_meshWorkers;
    void MeshWorkerLoop();

    // For profiling. Owned by World (the profiler drains every sink from one array).
    SampleSink& m_meshSink;
};