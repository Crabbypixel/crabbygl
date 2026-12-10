// LightingSystem: BFS flood-fill lighting, sunlight and torchlight (4 bits each). BuildLocalLight
// runs on load workers; InitChunkLight (on commit) and the block-edit updates run on the renderer thread.
#pragma once

#include "world/Chunk.h"

#include <mutex>
#include <queue>
#include <unordered_map>

class World;

struct LightNode
{
	LightNode(uint16_t idx, Chunk* c) : index(idx), chunk(c) {}

	uint16_t index;
	Chunk* chunk;
};

struct LightRemovalNode
{
	LightRemovalNode(uint16_t idx, uint8_t v, Chunk* c) : index(idx), val(v), chunk(c) {}

	uint16_t index;
	uint8_t val;
	Chunk* chunk;
};

class LightingSystem
{
private:
	World* m_world = nullptr;

	std::queue<LightNode> m_torchlightBFSQueue;
	std::queue<LightRemovalNode> m_torchlightRemovalBFSQueue;

	std::queue<LightNode> m_sunlightBFSQueue;
	std::queue<LightRemovalNode> m_sunlightRemovalBFSQueue;

	std::unordered_map<Chunk*, uint8_t> m_visitedChunks;

	void Touch(Chunk* c, int x, int z);
	void FlushDirty();

	Chunk* m_lastVisited = nullptr;
	void MarkVisited(Chunk* c);

	// Write lock of the chunk the BFS is currently writing (renderer thread only).
	// Every public entry point releases it before returning, so it never outlives a call.
	std::unique_lock<std::shared_mutex> m_writeLock;
	Chunk* m_lockedChunk = nullptr;
	void AcquireWriteLock(Chunk* c);
	void ReleaseWriteLock();

	// Non-copyable, non-movable.
	LightingSystem(const LightingSystem&) = delete;
	LightingSystem(LightingSystem&&) = delete;
	LightingSystem& operator=(const LightingSystem&) = delete;
	LightingSystem& operator=(LightingSystem&&) = delete;

	// Light accessors
	int  GetTorchlight(Chunk* chunk, int x, int y, int z);
	int  GetSunlight(Chunk* chunk, int x, int y, int z);
	void SetTorchlight(Chunk* chunk, int x, int y, int z, int val);
	void SetSunlight(Chunk* chunk, int x, int y, int z, int val);

	void SetTorchlightUnsafe(Chunk* chunk, int x, int y, int z, int val);
	void SetSunlightUnsafe(Chunk* chunk, int x, int y, int z, int val);

	// Torchlight BFS passes:
	void PropagateTorch();
	void RemoveTorch();

	// Sunlight BFS passes:
	void PropagateSunlight();
	void RemoveSunlight();

public:
	LightingSystem(World* world) : m_world(world) {}

	void InitChunkLight(Chunk* chunk);
	static void BuildLocalLight(Chunk& chunk);	// worker-side, chunk must be exclusively owned by the caller

	void NotifyBlockPlaced(int wx, int wy, int wz, BlockType type);
	void NotifyBlockRemoved(int wx, int wy, int wz);
	void Update();
};