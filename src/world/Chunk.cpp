#include "world/Chunk.h"

#include <vector>
#include <mutex>

#include "world/ChunkCodec.h"

BlockType Chunk::Get(int x, int y, int z) const noexcept
{
	if (!InBounds(x, y, z))
		return BlockType::AIR;

	std::shared_lock lock(chunkMutex);

	return GetUnchecked(x, y, z);
}

BlockType Chunk::Set(int x, int y, int z, BlockType type)
{
	if (!InBounds(x, y, z))
		return BlockType::AIR;
	
	std::unique_lock lock(chunkMutex);

	// Read under the same lock as the write: World::SetBlock decides the lighting update from it.
	const BlockType old = GetUnchecked(x, y, z);
	SetUnchecked(x, y, z, type);
	return old;
}

BlockType Chunk::GetUnchecked(int x, int y, int z) const
{
	return blocks[GetIndex(x, y, z)];
}

void Chunk::SetUnchecked(int x, int y, int z, BlockType type)
{
	int index = GetIndex(x, y, z);

	// Avoid unnecessary writes and dirtying the chunk if the block type is unchanged.
	if(blocks[index] == type)
		return;
	
	blocks[index] = type;

	dirty = true;
	modified = true;
	unsaved = true;
}

void Chunk::CopyBlocks(BlockArray& out) const
{
	std::shared_lock lock(chunkMutex);
	out = blocks;		// just copy
}

std::expected<void, std::string_view> Chunk::DecodeBlocks(std::span<const uint8_t> blob)
{
	// Called on load worker's private chunk -> lock is uncontended.
	// Added anyway if it ever gets called on a committed chunk.
	std::unique_lock lock(chunkMutex);
	return ChunkCodec::Decode(blob, blocks);
}