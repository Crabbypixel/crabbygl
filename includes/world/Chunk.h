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

	// Index - YXZ ordering
	[[nodiscard]] static constexpr int GetIndex(int x, int y, int z) noexcept
	{
		return (y * CX * CZ) + (x * CZ) + z;
	}

	// Light buffer - most significant 4 bits for skylight, least significant 4 bits for block light
	// Single color (white) block light
	uint8_t lightMap[CX][CY][CZ];

	// Friends read/write lightMap directly
	friend class ChunkMeshBuilder;
	friend class LightingSystem;

public:
	explicit Chunk(glm::ivec2 pos) : chunkPos(pos) { memset(lightMap, 0, sizeof(lightMap)); }
	Chunk(const Chunk&) = delete;
	Chunk(Chunk&&) = delete;
	Chunk& operator=(const Chunk&) = delete;
	Chunk& operator=(Chunk&&) = delete;

	// Protects: blocks & lightMap
	mutable std::shared_mutex chunkMutex;

	// World position of this chunk
	const glm::ivec2 chunkPos;

	// CRITICAL: renderer thread owns these flags, workers never modify them
	bool dirty = true;				// Needs mesh rebuild
	bool modified = false;			// Differs from the generator. Sticky: physics reads it, saving never clears it
	bool unsaved = false;			// Has edits not yet handed to the save path, cleared when a save is queued
	bool fromDisk = false;			// Set by the load worker before staging, read-only after commit. Generated water is at rest, disk water may flow
	
	// Biome per column, for grass tint - written by load worker before staging, read-only after commit.
	// Not saved, recomputed on load
	uint8_t biome[CX][CZ] = {};

	[[nodiscard]] BlockType Get(int x, int y, int z) const noexcept;
	[[nodiscard]] BlockType GetUnchecked(int x, int y, int z) const;
	BlockType Set(int x, int y, int z, BlockType type);		// Returns the block it replaced
	void SetUnchecked(int x, int y, int z, BlockType type);

	[[nodiscard]] uint8_t GetLightMap(int x, int y, int z) const noexcept { return lightMap[x][y][z]; }

	// Save path: copy under shared lock, so the caller can encode with no chunk lock held
	void CopyBlocks(BlockArray& out) const;

	// Load path: all-or-nothing. On error the blocks are untouched (still all air on a fresh chunk)
	[[nodiscard]] std::expected<void, std::string_view> DecodeBlocks(std::span<const uint8_t> blob);

	// Range check
	[[nodiscard]] static constexpr bool InBounds(int x, int y, int z) noexcept { return (x >= 0 && x < CX) 
																					 && (y >= 0 && y < CY) 
																					 && (z >= 0 && z < CZ); }
};
