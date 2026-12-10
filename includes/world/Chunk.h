// Chunk: one 16x256x16 column of blocks and its light map, the chunk's shared_mutex and the
// renderer-owned flags (dirty, modified, unsaved, fromDisk).
#pragma once
#include "world/BlockType.h"

#include <glm/glm.hpp>
#include <cstdint>
#include <atomic>
#include <shared_mutex>
#include <array>
#include <cstring>
#include <cstddef>
#include <expected>
#include <span>
#include <string_view>

constexpr int CX = 16;
constexpr int CY = 256;
constexpr int CZ = 16;
constexpr int CHUNK_VOLUME = CX * CY * CZ;
using BlockArray = std::array<BlockType, CHUNK_VOLUME>;

class Chunk
{
private:
	// Core block data
	// Linearized access for better cache performance in meshing and serialization
	// ** Z is the fastest moving axis, then X, then Y (YXZ order) to optimize for horizontal locality during meshing **
	BlockArray blocks{};

	// Index - YXZ ordering.
	[[nodiscard]] static constexpr int GetIndex(int x, int y, int z) noexcept
	{
		return (y * CX * CZ) + (x * CZ) + z;
	}

public:
	using LightArray = uint8_t[CX][CY][CZ];

	// Light buffer - most significant 4 bits for skylight, least significant 4 bits for block light.
	// Single color (white) block light. Packing is the chunk's job: everyone else goes through the accessors below.
private:
	LightArray lightMap;

public:
	explicit Chunk(glm::ivec2 pos) : chunkPos(pos) { memset(lightMap, 0, sizeof(lightMap)); }
	Chunk(const Chunk&) = delete;
	Chunk(Chunk&&) = delete;
	Chunk& operator=(const Chunk&) = delete;
	Chunk& operator=(Chunk&&) = delete;

	// Protects: blocks & lightMap.
	mutable std::shared_mutex chunkMutex;

	// World position of this chunk
	const glm::ivec2 chunkPos;

	// CRITICAL: renderer thread owns these flags, workers never modify them.
	bool dirty = true;				// needs mesh rebuild
	bool modified = false;			// differs from the generator. Sticky: physics reads it, saving never clears it
	bool unsaved = false;			// has edits not yet handed to the save path, cleared when a save is queued
	bool fromDisk = false;			// set by the load worker before staging, read-only after commit. Generated water is at rest, disk water may flow
	
	// Biome per column, for grass tint - written by load worker before staging, read-only after commit.
	// Not saved, recomputed on load.
	uint8_t biome[CX][CZ] = {};

	[[nodiscard]] BlockType Get(int x, int y, int z) const noexcept;
	[[nodiscard]] BlockType GetUnchecked(int x, int y, int z) const;
	BlockType Set(int x, int y, int z, BlockType type);		// returns the block it replaced
	void SetUnchecked(int x, int y, int z, BlockType type);

	/* Light access. Nothing here locks: same contract as GetUnchecked/SetUnchecked.
	 * The caller either holds chunkMutex (shared to read, unique to write: LightingSystem's write lock,
	 * the mesh workers' shared locks) or owns a chunk no other thread can see yet (load worker). */
	[[nodiscard]] uint8_t GetLightMap(int x, int y, int z) const noexcept { return lightMap[x][y][z]; }			  // both nibbles, for the vertex
	[[nodiscard]] int GetTorchlight(int x, int y, int z) const noexcept { return lightMap[x][y][z] & 0xF; }		  // lower nibble
	[[nodiscard]] int GetSunlight(int x, int y, int z) const noexcept { return (lightMap[x][y][z] >> 4) & 0xF; }  // higher nibble
	void SetTorchlightUnlocked(int x, int y, int z, int val) noexcept { lightMap[x][y][z] = (lightMap[x][y][z] & 0xF0) | static_cast<uint8_t>(val); }
	void SetSunlightUnlocked(int x, int y, int z, int val) noexcept { lightMap[x][y][z] = (lightMap[x][y][z] & 0xF) | (static_cast<uint8_t>(val) << 4); }

	// Whole array, for LightingSystem::BuildLocalLight only: a load worker's private chunk, before staging.
	// Its BFS works on both nibbles at once; per-element setters would only obscure it.
	[[nodiscard]] LightArray& LightData() noexcept { return lightMap; }

	// Save path: copy under shared lock, so the caller can encode with no chunk lock held.
	void CopyBlocks(BlockArray& out) const;

	// Load path: all-or-nothing. On error the blocks are untouched (still all air on a fresh chunk).
	[[nodiscard]] std::expected<void, std::string_view> DecodeBlocks(std::span<const uint8_t> blob);

	// Range check
	[[nodiscard]] static constexpr bool InBounds(int x, int y, int z) noexcept { return (x >= 0 && x < CX) 
																					 && (y >= 0 && y < CY) 
																					 && (z >= 0 && z < CZ); }
};
