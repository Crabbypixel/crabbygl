// ChunkStorage: everything that touches saves/region. The save worker, its queue, autosave,
// the in-flight counter that keeps a chunk from reloading before its save lands, and the disk read
// the load workers use.
//
// Thread protocol:
//   - QueueSave / AutosaveTick / SavesInFlight: renderer thread. A SaveJob is a block snapshot, so the
//     worker never sees a Chunk and the renderer may destroy the chunk right after queueing
//   - LoadFromDisk: load workers, on their private Chunk. RegionStore has its own mutex
//   - SaveAllNow: renderer thread, only after every worker is joined
#pragma once
#include "world/ChunkMap.h"
#include "world/RegionStore.h"
#include "debug/Profiler.h"

#include <glm/glm.hpp>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>

class ChunkStorage
{
public:
	ChunkStorage(std::filesystem::path regionDir, SampleSink& saveSink);
	~ChunkStorage();		// stops + joins if World didn't (exception path)

	ChunkStorage(const ChunkStorage&) = delete;
	ChunkStorage& operator=(const ChunkStorage&) = delete;

	void Start();
	void RequestStop();		// the worker still writes everything queued before it exits
	void Join();

	// Snapshot + clear unsaved + enqueue.
	void QueueSave(Chunk& chunk);

	// Every autosave interval, queue a save for every chunk with unsaved edits (render thread).
	void AutosaveTick(ChunkMap& chunks);

	// Shutdown: write every unsaved chunk directly. Workers must already be joined.
	void SaveAllNow(ChunkMap& chunks);

	// Disk IO: Used by load workers. False = never saved or rejected: the caller generates the chunk.
	[[nodiscard]] bool LoadFromDisk(Chunk& chunk, glm::ivec2 coord);

	// Copy, so the caller's view loop runs without holding the save mutex.
	[[nodiscard]] std::unordered_map<glm::ivec2, int, IVec2Hash> SavesInFlight();

	// For profiler
	[[nodiscard]] int PendingSaves();

private:
    // -------- Save worker --------
    // Region files under saves/region, written by the save worker (and by UnloadChunks at shutdown,
    // after the workers are joined); read by load workers. Its own mutex makes that safe.
    RegionStore m_regions;

    // A save job is a snapshot of the blocks, not the chunk: the chunk can stay in the map
    // (autosave) or be destroyed right away (unload) while the worker encodes the copy.
    struct SaveJob
    {
        glm::ivec2 coord;
        std::unique_ptr<BlockArray> blocks;     // 64 KiB on heap
    };
    std::queue<SaveJob> m_chunkSaveQueue;

    std::mutex m_chunkSaveMutex;
    std::condition_variable m_chunkSaveCV;

    // A chunk can have multiple snapshots queued for saving to disk. The first save finishing must not
    // make the coordinate available when a second snapshot is queued during unloading. Check for 0 if when
    // loading a chunk because the loaded chunk must have the saves of the two snapshots previously queued.
    std::unordered_map<glm::ivec2, int, IVec2Hash> m_savesInFlight;

    // Global atomic shutdown flag for workers to exit.
    // Set under m_chunkSaveMutex, so the worker can't miss it between its check and its wait.
    std::atomic<bool> m_shutdown{ false };

    // Encode + store. Save worker, or the render thread at shutdown after workers are joined.
    bool WriteBlocks(glm::ivec2 coord, const BlockArray& blocks);

    // Autosave: renderer thread only.
    static constexpr std::chrono::seconds AUTOSAVE_INTERVAL{ 30 };
    std::chrono::steady_clock::time_point m_lastAutosave = std::chrono::steady_clock::now();

    // Use a single thread for saving chunks to disk.
    std::thread m_chunkSaveWorker;
    void SaveWorkerLoop();

    // For profiling. Owned by World (the profiler drains every sink from one array).
    SampleSink& m_saveSink;
};