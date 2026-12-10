// Thread names: see the header comment in World.h.
#include "world/MeshScheduler.h"
#include "world/ChunkMeshBuilder.h"

#include <algorithm>
#include <chrono>

MeshScheduler::~MeshScheduler()
{
	RequestStop();
	Join();
}

void MeshScheduler::Start(int count)
{
	for (int i = 0; i < count; ++i)
		m_meshWorkers.emplace_back([this] { MeshWorkerLoop(); });
}

void MeshScheduler::RequestStop()
{
	{
		std::lock_guard l(m_meshJobMutex);
		m_shutdown = true;
	}
	m_meshJobCV.notify_all();
}

void MeshScheduler::Join()
{
	for (auto& t : m_meshWorkers)
		if (t.joinable())
			t.join();

	m_meshWorkers.clear();
}

void MeshScheduler::Schedule(ChunkMap& chunks, glm::ivec2 playerChunk)
{
    auto getChunkFromChunkCoords = [&](glm::ivec2 c) -> Chunk* {
        auto it = chunks.find(c);
        return it != chunks.end() ? it->second.get() : nullptr;
        };

    // Phase 1: Enqueue dirty chunks to mesh workers.
    // There are two places where sorting chunks on player position is important: (1) Here in phase 1, and (2) in phase 2 (few lines down below)
    // (1) Sort chunks relative to player in this phase as we prioritize to mesh the chunks nearest to player to load closer chunks faster.
    // Collected and sorted BEFORE taking the locks: `chunks` and `dirty` are renderer-only, and while the
    // locks are held no mesh worker can pop a job or release its guards.
    std::vector<glm::ivec2> chunksPosSortedToPlayer;
    chunksPosSortedToPlayer.reserve(chunks.size());

    for (auto& [pos, c] : chunks)
        if (c->dirty)
            chunksPosSortedToPlayer.push_back(pos);

    // Sort relative to player.
    std::sort(chunksPosSortedToPlayer.begin(), chunksPosSortedToPlayer.end(), [&](glm::ivec2 a, glm::ivec2 b) {
        const glm::ivec2 da = a - playerChunk, db = b - playerChunk;
        return da.x * da.x + da.y * da.y < db.x * db.x + db.y * db.y;
        });

    int jobsPushed = 0;
    {
        std::lock_guard lockQ(m_meshJobMutex);
        std::lock_guard lockR(m_chunkMeshUsageGuardMutex);

        for (const glm::ivec2& chunkPos : chunksPosSortedToPlayer)
        {
            Chunk* chunk = chunks.find(chunkPos)->second.get();

            // Only mesh dirty chunks
            if (!chunk->dirty)
                continue;

            // Skip if already present
            if (m_chunkMeshUsageGuards.contains(chunkPos))
                continue;

            // Protect coord (and +8 neighbors) from unload/deletion later by the main thread.
            m_chunkMeshUsageGuards[chunkPos]++;
            for (auto& neighborPos : NEIGHBOR_OFFSETS)
                ++m_chunkMeshUsageGuards[chunkPos + neighborPos];    // we check if this coord is present in worker thread, no need to check now

            // Do this to ensure the worker thread can access the chunk data without worrying about concurrent deletion by the main thread.
            // ChunkMeshBuilder reads neighbor chunks for face culling, AO and light at chunk borders.
            MeshJob job;
            job.coord = chunkPos;
            job.chunk = chunk;
            job.nPX = getChunkFromChunkCoords(chunkPos + glm::ivec2{ 1,  0 });
            job.nNX = getChunkFromChunkCoords(chunkPos + glm::ivec2{ -1,  0 });
            job.nPZ = getChunkFromChunkCoords(chunkPos + glm::ivec2{ 0,  1 });
            job.nNZ = getChunkFromChunkCoords(chunkPos + glm::ivec2{ 0, -1 });
            job.nPX_PZ = getChunkFromChunkCoords(chunkPos + glm::ivec2{ 1,  1 });   // (+X, +Z)
            job.nPX_NZ = getChunkFromChunkCoords(chunkPos + glm::ivec2{ 1, -1 });   // (+X, -Z)
            job.nNX_PZ = getChunkFromChunkCoords(chunkPos + glm::ivec2{ -1,  1 });   // (-X, +Z)
            job.nNX_NZ = getChunkFromChunkCoords(chunkPos + glm::ivec2{ -1, -1 });   // (-X, -Z)

            m_meshJobQueue.push(job);
            chunk->dirty = false;
            ++jobsPushed;
        }
    }

    // Wake up workers only if there's a job, if only one job was queued,
    // notify one worker else notify all workers and pick up jobs.
    if (jobsPushed == 1)
        m_meshJobCV.notify_one();
    else if (jobsPushed > 1)
        m_meshJobCV.notify_all();
}

void MeshScheduler::Drain(glm::ivec2 playerChunk, MeshUploads& opaqueOut, MeshUploads& waterOut)
{
    // Phase 2: Drain mesh staging, move the meshes from the staging region to local main thread memory
    // (2) Sort chunks relative to player here as well since the relative ordering done by sorting last time might have changed
    // now due to different mesh workers.
    
    // Drain the nearest chunks to player.
    auto drainNearest = [&](auto& staging, auto& out)
    {
        std::vector<glm::ivec2> ready;
        ready.reserve(staging.size());

        for (auto& [c, _] : staging)
            ready.push_back(c);

        // Everything staged is uploaded this frame, nearest first.
        std::sort(ready.begin(), ready.end(), [&](const glm::ivec2& a, const glm::ivec2& b) {
            const glm::ivec2 da = a - playerChunk, db = b - playerChunk;
            return da.x * da.x + da.y * da.y < db.x * db.x + db.y * db.y;
            });

        // Upload
        for (const glm::ivec2& c : ready)
        {
            auto it = staging.find(c);
            out.push_back({ it->first, std::move(it->second) });
            staging.erase(it);
        }
    };
    
    std::lock_guard lock(m_meshStagingMutex);
    drainNearest(m_meshStaging, opaqueOut);
    drainNearest(m_waterMeshStaging, waterOut);   
}

bool MeshScheduler::IsPinned(glm::ivec2 coord)
{
    std::lock_guard lock(m_chunkMeshUsageGuardMutex);
    return m_chunkMeshUsageGuards.contains(coord);
}

int MeshScheduler::QueuedJobs()
{
    std::lock_guard lock(m_meshJobMutex);
    return static_cast<int>(m_meshJobQueue.size());
}

int MeshScheduler::StagedMeshes()
{
    std::lock_guard lock(m_meshStagingMutex);
    return static_cast<int>(m_meshStaging.size());
}

void MeshScheduler::MeshWorkerLoop()
{
    std::vector<Vertex> opaqueVerts;
    std::vector<Vertex> waterVerts;
    opaqueVerts.reserve(CX * CZ * 64);
    waterVerts.reserve(CX * CZ);

    while (true)
    {
        // Contains information about chunk coord, pointers to 
        // current chunk and all its 8 neighbors 
        // (no need to access map, this results in reduced hashing).

        // 1. Obtain chunk to mesh.
        MeshJob job;
        {
            std::unique_lock lock(m_meshJobMutex);
            m_meshJobCV.wait(lock, [&] {          // wake on a job or on shutdown
                return !m_meshJobQueue.empty() || m_shutdown;
                });

            // Exit on shutdown even with work left: a mesh that is never drawn needs no building.
            if (m_shutdown)
                break;

            // Pop out a mesh job from the queue for further processing: generate mesh.
            job = m_meshJobQueue.front();
            m_meshJobQueue.pop();
        }

        // 2. Now chunk coord is owned, build the vertices.
        {
            opaqueVerts.clear();
            waterVerts.clear();

            if (job.chunk)
            {
                auto t0 = std::chrono::steady_clock::now();
                ChunkMeshBuilder::Build(
                    *job.chunk,
                    job.nPX, job.nNX,
                    job.nPZ, job.nNZ,
                    job.nPX_PZ, job.nPX_NZ,
                    job.nNX_PZ, job.nNX_NZ,
                    opaqueVerts, waterVerts
                );
                m_meshSink.Push(std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count());
            }
        }

        // 3. Push built vertices to staging.
        {
            std::lock_guard lock(m_meshStagingMutex);

            std::vector<Vertex> toStageOpaqueVerts;
            toStageOpaqueVerts.swap(opaqueVerts);

            std::vector<Vertex> toStageWaterVerts;
            toStageWaterVerts.swap(waterVerts);

            m_meshStaging[job.coord] = std::move(toStageOpaqueVerts);
            m_waterMeshStaging[job.coord] = std::move(toStageWaterVerts);
        }

        // 4. Decrement refcounts, so that the chunk can be unloaded (unguard now).
        {
            std::lock_guard lock(m_chunkMeshUsageGuardMutex);

            // Decrement coord itself
            m_chunkMeshUsageGuards[job.coord]--;
            if (m_chunkMeshUsageGuards[job.coord] == 0)
                m_chunkMeshUsageGuards.erase(job.coord);

            // Decrement neighbors
            for (auto& neighborPos : NEIGHBOR_OFFSETS)
            {
                glm::ivec2 nb = job.coord + neighborPos;
                auto it = m_chunkMeshUsageGuards.find(nb);
                if (it != m_chunkMeshUsageGuards.end())
                {
                    (it->second)--;
                    if (it->second <= 0)
                        m_chunkMeshUsageGuards.erase(it->first);
                }
            }
        }
    }
}