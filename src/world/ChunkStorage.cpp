// Thread names: see the header comment in World.h.
#include "world/ChunkStorage.h"
#include "world/ChunkCodec.h"
#include "debug/Log.h"

#include <optional>
#include <utility>
#include <vector>

ChunkStorage::ChunkStorage(std::filesystem::path regionDir, SampleSink& saveSink)
	: m_regions(std::move(regionDir)), m_saveSink(saveSink) {}

ChunkStorage::~ChunkStorage()
{
	RequestStop();
	Join();
}

void ChunkStorage::Start()
{
	m_chunkSaveWorker = std::thread(&ChunkStorage::SaveWorkerLoop, this);
}

void ChunkStorage::RequestStop()
{
	{
		std::lock_guard lock(m_chunkSaveMutex);
		m_shutdown = true;
	}
	m_chunkSaveCV.notify_all();
}

void ChunkStorage::Join()
{
	if (m_chunkSaveWorker.joinable())
		m_chunkSaveWorker.join();
}

bool ChunkStorage::WriteBlocks(glm::ivec2 coord, const BlockArray& blocks)
{
	std::vector<uint8_t> blob = ChunkCodec::Encode(blocks);

	// Logs its own errors. On failure the previous version on disk is still intact (copy-on-write).
	return m_regions.Write(coord, blob);
}

void ChunkStorage::QueueSave(Chunk& chunk)
{
	// Snapshot on the render thread: the only writer of committed chunks, so the copy is the chunk exactly as of this frame.
	SaveJob job{ chunk.chunkPos, std::make_unique_for_overwrite<BlockArray>() };
	chunk.CopyBlocks(*job.blocks);

	// Cleared here, not when the write lands: an edit after this point must queue a NEW snapshot.
	chunk.unsaved = false;

	// Push to the queue
	{
		std::lock_guard lock(m_chunkSaveMutex);
		++m_savesInFlight[chunk.chunkPos];
		m_chunkSaveQueue.push(std::move(job));
	}
	m_chunkSaveCV.notify_one();
}

void ChunkStorage::AutosaveTick(ChunkMap& chunks)
{
	const auto now = std::chrono::steady_clock::now();
	if (now - m_lastAutosave < AUTOSAVE_INTERVAL)
		return;

	m_lastAutosave = now;

	// Only chunks edited since their last snapshot: a few per minute of play, each ~5 us to copy.
	for (auto& [_, chunk] : chunks)
		if (chunk->unsaved)
			QueueSave(*chunk);
}

void ChunkStorage::SaveAllNow(ChunkMap& chunks)
{
	// Save modified chunks
	for (auto& [_, chunk] : chunks)
	{
		if (chunk->unsaved)
		{
			// Workers are already joined (Main calls StopAllWorkers first), so write directly.
			// Heap snapshot: 64 KiB on the stack is the Emscripten pthread-stack limit.
			auto snapshot = std::make_unique_for_overwrite<BlockArray>();
			chunk->CopyBlocks(*snapshot);
			WriteBlocks(chunk->chunkPos, *snapshot);
			chunk->unsaved = false;
		}
	}
}

bool ChunkStorage::LoadFromDisk(Chunk& chunk, glm::ivec2 coord)
{
	const std::optional<std::vector<uint8_t>> blob = m_regions.Read(coord);
	if (!blob)
		return false;                   // never saved: the caller generates it

	// DecodeBlocks leaves the chunk untouched on failure, so the caller's GenerateChunk starts from clean air.
	if (auto decoded = chunk.DecodeBlocks(*blob); !decoded)
	{
		Log::Warn("Saved chunk {},{} rejected ({}), regenerating", coord.x, coord.y, decoded.error());
		return false;
	}

	return true;
}

std::unordered_map<glm::ivec2, int, IVec2Hash> ChunkStorage::SavesInFlight()
{
	std::lock_guard lock(m_chunkSaveMutex);
	return m_savesInFlight;
}

int ChunkStorage::PendingSaves()
{
	std::lock_guard lock(m_chunkSaveMutex);
	return static_cast<int>(m_savesInFlight.size());
}

void ChunkStorage::SaveWorkerLoop()
{
	std::queue<SaveJob> batch;

	while (true)
	{
		// Take EVERYTHING queued in one lock: an autosave burst or a fast flight costs one
		// wake-up and one lock, not one per chunk.
		{
			std::unique_lock lock(m_chunkSaveMutex);
			m_chunkSaveCV.wait(lock, [&] {                       // wakeup when queue is NOT empty or when shutdown triggered
				return !m_chunkSaveQueue.empty() || m_shutdown;
				});

			if (m_shutdown && m_chunkSaveQueue.empty())
				break;

			batch.swap(m_chunkSaveQueue);                        // m_chunkSaveQueue is now empty
		}

		// FIFO within the batch, and batches in order: two snapshots of one chunk land oldest-first.
		while (!batch.empty())
		{
			SaveJob job = std::move(batch.front());
			batch.pop();

			const auto t0 = std::chrono::steady_clock::now();
			WriteBlocks(job.coord, *job.blocks);
			const auto t1 = std::chrono::steady_clock::now();
			m_saveSink.Push(std::chrono::duration<float, std::milli>(t1 - t0).count());

			// Release only once this job is on disk. Per job, not per batch, so a reload of
			// an early chunk isn't held back by the rest of the batch.
			std::lock_guard lock(m_chunkSaveMutex);
			if (auto it = m_savesInFlight.find(job.coord); it != m_savesInFlight.end() && --it->second == 0)
				m_savesInFlight.erase(it);
		}
	}
}