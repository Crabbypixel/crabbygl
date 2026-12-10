// BlockRegistry: per-block data. Atlas tile indices (Tiles), the BlockDef table (faces, tint, flags,
// light emission) and the flag queries (IsOpaque, IsSolid, ...).
#pragma once
#include <glm/glm.hpp>
#include <cstdint>

enum class BlockType : uint8_t;
struct BlockInstance;

namespace Tiles
{
	// Row 0 (0 - 15)
	constexpr int DIRT = 0;
	constexpr int GRASS_TOP = 1;
	constexpr int GRASS_OVERLAY = 2;
	constexpr int STONE = 3;
	constexpr int BEDROCK = 4;
	constexpr int BRICK = 5;
	constexpr int SANDSTONE_TOP = 6;
	constexpr int SANDSTONE_SIDES = 7;
	constexpr int SANDSTONE_BOTTOM = 8;
	constexpr int COBBLESTONE = 9;
	constexpr int PLANK = 10;
	constexpr int GLASS = 11;
	constexpr int SMOOTH_STONE = 12;
	constexpr int SAPLING = 13;
	constexpr int ROSE = 14;
	constexpr int DANDELION = 15;

	// Row 1 (16 - 31)
	constexpr int SAND = 16;
	constexpr int GRAVEL = 17;
	constexpr int GLOWSTONE = 18;
	constexpr int SNOW = 19;
	constexpr int ICE = 20;
	constexpr int CLAY = 21;
	constexpr int CACTUS_TOP = 22;
	constexpr int CACTUS_SIDES = 23;
	constexpr int GRASS = 29;
	constexpr int RED_MUSHROOM = 30;
	constexpr int BROWN_MUSHROOM = 31;

	// Row 2 (32 - 47)
	constexpr int ORE_GOLD = 32;
	constexpr int ORE_IRON = 33;
	constexpr int ORE_COAL = 34;
	constexpr int ORE_DIAMOND = 35;
	constexpr int DEAD_BUSH = 45;
	constexpr int FERN = 46;
	constexpr int OXEYE_DAISY = 47;

	// Row 3 (48 - 63)
	constexpr int WATER = 48;
	constexpr int BLUE_ORCHID = 61;
	constexpr int CORNFLOWER = 62;
	constexpr int RED_TULIP = 63;

	// Row 4 (64 - 79)
	constexpr int OAK_LOG_SIDE_1 = 64;
	constexpr int OAK_LOG_SIDE_2 = 65;
	constexpr int OAK_LOG_TOP = 66;
	constexpr int OAK_LEAVES = 67;
	constexpr int SPRUCE_LOG_SIDE_1 = 68;
	constexpr int SPRUCE_LOG_SIDE_2 = 69;
	constexpr int SPRUCE_LOG_TOP = 70;
	constexpr int SPRUCE_LEAVES = 71;
	constexpr int BIRCH_LOG_SIDE_1 = 72;
	constexpr int BIRCH_LOG_SIDE_2 = 73;
	constexpr int BIRCH_LOG_TOP = 74;
	constexpr int BIRCH_LEAVES = 75;
	constexpr int ORANGE_TULIP = 77;
	constexpr int WHITE_TULIP = 78;
	constexpr int PINK_TULIP = 79;
}

struct BlockDef
{
	const char* name;
	int faces[6];
	int overlay = -1;
	glm::vec4 tint;
	uint16_t flags;
	float hardness;		// not read yet: no mining, values are placeholders
	bool useOverlay;
	uint8_t lightEmission;
};

enum BlockFlags : uint16_t
{
	BLOCK_OPAQUE = 1 << 0,
	BLOCK_SOLID = 1 << 1,
	BLOCK_TRANSPARENT = 1 << 2,
	BLOCK_TRANSLUCENT = 1 << 3,
	BLOCK_EMISSIVE = 1 << 4,
	BLOCK_CROSS = 1 << 5,
	BLOCK_WATER = 1 << 6
};

[[nodiscard]] const BlockDef& GetDef(BlockType t) noexcept;
[[nodiscard]] bool IsOpaque(BlockType t) noexcept;
[[nodiscard]] bool IsTransparent(BlockType t) noexcept;
[[nodiscard]] bool IsSolid(BlockType t) noexcept;
[[nodiscard]] bool IsTranslucent(BlockType t) noexcept;
[[nodiscard]] bool IsCross(BlockType t) noexcept;
[[nodiscard]] bool IsWater(BlockType t) noexcept;