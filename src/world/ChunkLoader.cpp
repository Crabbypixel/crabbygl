// Thread names: see the header comment in World.h.
#include "world/ChunkLoader.h"
#include "world/ChunkStorage.h"
#include "world/LightingSystem.h"
#include "world/TerrainGen.h"

#include <algorithm>
#include <chrono>
#include <memory>

ChunkLoader::ChunkLoader(const TerrainGen& terrainGen, ChunkStorage& storage, SampleSink& terrainSink, SampleSink& diskLoadSink, SampleSink& lightSink)
    : m_terrainGen(terrainGen), m_storage(storage), m_terrainSink(terrainSink), m_diskLoadSink(diskLoadSink), m_lightSink(lightSink) {}

ChunkLoader::~ChunkLoader()
{
    RequestStop();
    Join();
}

void ChunkLoader::Start(int count)
{
    m_shutdown = false;
    for (int i = 0; i < count; ++i)
        m_chunkLoadWorkers.emplace_back([this] { ChunkLoadWorkerLoop(); });
}

void ChunkLoader::RequestStop()
{
    // Initiate shutdown
    { std::lock_guard l(m_chunkLoadJobMutex); m_shutdown = true; }

    // Wake all sleeping workers so they exit.
    m_chunkLoadJobCV.notify_all();
}

void ChunkLoader::Join()
{
    for (auto& t : m_chunkLoadWorkers)
        if (t.joinable())
            t.join();

    m_chunkLoadWorkers.clear();
}

void ChunkLoader::Request(const std::vector<glm::ivec2>& chunksToLoad, glm::ivec2 playerChunk, int viewDist)
{
    auto distSq = [&playerChunk](glm::ivec2 c)
    {
        const glm::ivec2 d = c - playerChunk;
        return d.x * d.x + d.y * d.y;
    };

    // Actually load
    std::lock_guard lockQ(m_chunkLoadJobMutex);

    // Coords queued for an earlier position that are now out of view would still be generated,
    // committed, and unloaded again on the next pass: drop them. A coord still in the queue was
    // never popped, so no worker has it and its reservation can go too (it may be re-queued later).
    std::deque<glm::ivec2> kept;

    for (glm::ivec2 c : m_chunkLoadJobQueue)
    {
        if (distSq(c) <= viewDist * viewDist)
            kept.push_back(c);
        else
            m_chunkLoadReservations.erase(c);
    }

    // Out-of-range chunks have been removed from the queue.
    // Queue new chunks within render distance.
    m_chunkLoadJobQueue.swap(kept);

    for (auto& chunkCoord : chunksToLoad)
    {
        // Already queued: skip.
        if (m_chunkLoadReservations.contains(chunkCoord))
            continue;

        // Queue the coord of the to-be-loaded chunk.
        m_chunkLoadJobQueue.push_back(chunkCoord);
        m_chunkLoadReservations.insert(chunkCoord);
    }

    // Old entries were sorted around the old position: re-sort the whole queue nearest-first.
    std::sort(m_chunkLoadJobQueue.begin(), m_chunkLoadJobQueue.end(), [&](glm::ivec2 a, glm::ivec2 b) { return distSq(a) < distSq(b); });

    m_chunkLoadJobCV.notify_all();
}

void ChunkLoader::TakeFinished(ChunkMap& out)
{
    std::lock_guard lock(m_generatedChunkStagingMutex);
    out.swap(m_generatedChunkStaging);
}

int ChunkLoader::QueuedJobs()
{
    std::lock_guard lock(m_chunkLoadJobMutex);
    return static_cast<int>(m_chunkLoadJobQueue.size());
}

bool ChunkLoader::FillChunk(Chunk& chunk, glm::ivec2 coord)
{
    // Biome per column for the mesher's grass tint. Pure function of (seed, x, z): same for generated and loaded chunks.
    for (int x = 0; x < CX; ++x)
        for (int z = 0; z < CZ; ++z)
            chunk.biome[x][z] = static_cast<uint8_t>(m_terrainGen.ClimateAt(coord.x * CX + x, coord.y * CZ + z).biome);

    // Try loading from disk first
    if (m_storage.LoadFromDisk(chunk, coord))
        return true;

    m_terrainGen.GenerateChunk(chunk, coord);
    return false;
}

void ChunkLoader::ChunkLoadWorkerLoop()
{
    while (true)
    {
        // Get the coord of the chunk to be loaded safely.
        glm::ivec2 coord;
        {
            std::unique_lock lock(m_chunkLoadJobMutex);
            m_chunkLoadJobCV.wait(lock, [&] {         // wakeup when queue is NOT empty or when shutdown triggered
                return !m_chunkLoadJobQueue.empty() || m_shutdown;
                });

            if (m_shutdown)         // abort immediately on shutdown; unbuilt chunks can be safely discarded
                break;

            coord = m_chunkLoadJobQueue.front();
            m_chunkLoadJobQueue.pop_front();
        }

        // Fill into worker-local chunk
        auto chunk = std::make_unique<Chunk>(coord);                  // make this on heap

        // No need to lock this, no shared resource used in this function.
        const auto t0 = std::chrono::steady_clock::now();
        bool fromDisk = FillChunk(*chunk, coord);
        chunk->fromDisk = fromDisk;
        const auto t1 = std::chrono::steady_clock::now();

        // Initialize lighting
        LightingSystem::BuildLocalLight(*chunk);
        const auto t2 = std::chrono::steady_clock::now();

        using Ms = std::chrono::duration<float, std::milli>;
        (fromDisk ? m_diskLoadSink : m_terrainSink).Push(Ms(t1 - t0).count());
        m_lightSink.Push(Ms(t2 - t1).count());

        // Move the chunk to staged section and remove the coord from queue.
        {
            std::lock_guard lock(m_generatedChunkStagingMutex);
            m_generatedChunkStaging[coord] = std::move(chunk);        // constant-time operation, just moving the unique_ptr
        }
    }
}
