// ChunkLoader: the load worker pool. The renderer thread hands it coords to load (Request) and takes
// finished chunks back (TakeFinished); workers fill each chunk from disk or TerrainGen, then build its
// local light, all on a private Chunk no other thread can see.
//
// Thread protocol:
//   - A coord is reserved from Request until World commits the chunk to the map and calls Release.
//     That keeps the renderer from queueing the same coord twice (see the comment in CommitGeneratedChunks)
//   - Reservations are renderer-only: no lock. The job queue and staging each have their own mutex,
//     and a worker holds one of them at a time
//   - Workers never touch the chunk map
#pragma once
#include "world/ChunkMap.h"
#include "debug/Profiler.h"

#include <glm/glm.hpp>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>

class TerrainGen;
class ChunkStorage;

class ChunkLoader
{
public:
	ChunkLoader(const TerrainGen& terrainGen, ChunkStorage& chunkStorage, SampleSink& terrainSink, SampleSink& diskLoadSink, SampleSink& lightSink);
	~ChunkLoader();				// stops + joins if World didn't (exception path)

	ChunkLoader(const ChunkLoader&) = delete;
	ChunkLoader& operator=(const ChunkLoader&) = delete;

	void Start(int count);
	void RequestStop();			// wake every worker; each exits without loading what is still queued
	void Join();

	[[nodiscard]] bool StopRequested() const noexcept { return m_shutdown; }
	[[nodiscard]] int WorkerCount() const noexcept { return static_cast<int>(m_chunkLoadWorkers.size()); }

	// Drop queued coords now out of view, queue the new ones (sorted nearest-first by the caller),
    // re-sort the whole queue around playerChunk and wake the workers.
	void Request(const std::vector<glm::ivec2>& chunksToLoad, glm::ivec2 playerChunk, int viewDist);

	// Move every finished chunk into out.
	void TakeFinished(ChunkMap& out);

	// Queued or loaded but not committed yet.
	[[nodiscard]] bool IsReserved(glm::ivec2 coord) const { return m_chunkLoadReservations.contains(coord); }

	// Renderer thread. The chunk is in the map now: its coord may be queued again after a later unload.
	void Release(glm::ivec2 coord) { m_chunkLoadReservations.erase(coord); }

	// For profiler
	[[nodiscard]] int QueuedJobs();

private:
	// -------- Load workers --------
	// Chunk Job queue: main thread pushes coords to load, workers pop the front.
	// A deque, not a queue: the renderer drops out-of-view coords and re-sorts it when the player changes chunk.
	std::deque<glm::ivec2> m_chunkLoadJobQueue;
	std::mutex m_chunkLoadJobMutex;
	std::condition_variable m_chunkLoadJobCV;

	// Staging: workers push loaded chunks, main promotes.
	ChunkMap m_generatedChunkStaging;
	std::mutex m_generatedChunkStagingMutex;

	// Prevents duplicate load scheduling: main thread only.
	std::unordered_set<glm::ivec2, IVec2Hash> m_chunkLoadReservations;

	// Global atomic shutdown flag for workers to exit.
	// Set under m_chunkLoadJobMutex, so a worker can't miss it between its check and its wait.
	std::atomic<bool> m_shutdown{ false };

	// Chunk workers
	std::vector<std::thread> m_chunkLoadWorkers;
	void ChunkLoadWorkerLoop();

	// Called by worker thread to fill chunk - fetch from disk or generate terrain (if new chunk).
	[[nodiscard]] bool FillChunk(Chunk& chunk, glm::ivec2 coord);

	// Owned by World. TerrainGen is const and pure; ChunkStorage::LoadFromDisk goes through RegionStore's mutex.
	const TerrainGen& m_terrainGen;
	ChunkStorage& m_storage;

	// For profiling. Owned by World (the profiler drains every sink from one array).
	SampleSink& m_terrainSink;
	SampleSink& m_diskLoadSink;
	SampleSink& m_lightSink;
};