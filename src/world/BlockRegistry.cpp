#include "world/BlockRegistry.h"
#include "world/Chunk.h"

#include <cassert>

using namespace Tiles;

constexpr glm::vec4 kNoTint{ 1.0f, 1.0f, 1.0f, 1.0f };

static constexpr BlockDef Cube(const char* name, int tile, uint16_t flags = BLOCK_OPAQUE | BLOCK_SOLID,
	float hardness = 1.5f, uint8_t light = 0, glm::vec4 tint = kNoTint)
{
	return { name,{ tile, tile, tile, tile, tile, tile }, -1, tint, flags, hardness, false, light };
}

static constexpr BlockDef Column(const char* name, int top, int bottom, int side,
	uint16_t flags = BLOCK_OPAQUE | BLOCK_SOLID, float hardness = 1.5f)
{
	return { name,{ top, bottom, side, side, side, side }, -1, kNoTint, flags, hardness, false, 0 };
}

static constexpr BlockDef LogX(const char* name, int top, int side2)
{
	return { name,{ side2, side2, top, top, side2, side2 }, -1, kNoTint, BLOCK_OPAQUE | BLOCK_SOLID, 1.5f, false, 0 };
}

static constexpr BlockDef LogY(const char* name, int top, int side1)
{
	return { name,{ top, top, side1, side1, side1, side1 }, -1, kNoTint, BLOCK_OPAQUE | BLOCK_SOLID, 1.5f, false, 0 };
}

static constexpr BlockDef LogZ(const char* name, int top, int side1, int side2)
{
	return { name,{ side1, side1, side2, side2, top, top }, -1, kNoTint, BLOCK_OPAQUE | BLOCK_SOLID, 1.5f, false, 0 };
}

static constexpr BlockDef Cross(const char* name, int tile, glm::vec4 tint = kNoTint)
{
	return { name,{ tile, tile, tile, tile, tile, tile }, -1, tint, BLOCK_TRANSPARENT | BLOCK_CROSS, 0.0f, false, 0 };
}

// +Y -Y +X -X +Z -Z
const BlockDef BLOCK_DEFS[] =
{
	/* 0*/ Cube("Air",             0,            BLOCK_TRANSPARENT,               0.0f),
	/* 1*/ Cube("Dirt",            DIRT),
	/* 2*/ { "Grass Block", { GRASS_TOP, DIRT, DIRT, DIRT, DIRT, DIRT }, GRASS_OVERLAY,{ 0.55f, 0.90f, 0.28f, 1.0f }, BLOCK_OPAQUE | BLOCK_SOLID, 0.6f, true, 0 },
	/* 3*/ Cube("Stone",           STONE),
	/* 4*/ Cube("Bedrock",         BEDROCK,      BLOCK_OPAQUE | BLOCK_SOLID,      10000.0f),
	/* 5*/ Cube("Brick",           BRICK),
	/* 6*/ LogY("Oak Log",         OAK_LOG_TOP,  OAK_LOG_SIDE_1),
	/* 7*/ Cube("Oak Leaves",      OAK_LEAVES,   BLOCK_TRANSLUCENT | BLOCK_SOLID, 10000.0f),
	/* 8*/ Cube("Cobblestone",     COBBLESTONE),
	/* 9*/ Cube("Planks",          PLANK),
	/*10*/ Cube("Sand",            SAND),
	/*11*/ Cube("Gravel",          GRAVEL),
	/*12*/ Cube("Glass",           GLASS,        BLOCK_TRANSLUCENT | BLOCK_SOLID, 10000.0f),
	/*13*/ Cube("Gold Ore",        ORE_GOLD),
	/*14*/ Cube("Iron Ore",        ORE_IRON),
	/*15*/ Cube("Coal Ore",        ORE_COAL),
	/*16*/ Cube("Diamond Ore",     ORE_DIAMOND),
	/*17*/ Cube("Smooth Stone",    SMOOTH_STONE),

	/*18*/ Cross("Sapling",        SAPLING),
	/*19*/ Cross("Rose",           ROSE),
	/*20*/ Cross("Dandelion",      DANDELION),
	/*21*/ Cross("Brown Mushroom", BROWN_MUSHROOM),
	/*22*/ Cross("Red Mushroom",   RED_MUSHROOM),
	/*23*/ Cross("Grass",          GRASS,{ 0.592f, 0.902f, 0.239f, 1.0f }),

	/*24*/ LogX("Oak Log",         OAK_LOG_TOP,  OAK_LOG_SIDE_2),
	/*25*/ LogZ("Oak Log",         OAK_LOG_TOP,  OAK_LOG_SIDE_1, OAK_LOG_SIDE_2),
	/*26*/ Cube("Glowstone",       GLOWSTONE,    BLOCK_OPAQUE | BLOCK_SOLID,      1.5f, 15),
	/*27*/ Cube("Water",           WATER,        BLOCK_WATER | BLOCK_TRANSLUCENT, 0.0f),
	/*28*/ Cube("Flowing Water",   WATER,        BLOCK_WATER | BLOCK_TRANSLUCENT, 0.0f),
	/*29*/ Cube("Flowing Water",   WATER,        BLOCK_WATER | BLOCK_TRANSLUCENT, 0.0f),
	/*30*/ Cube("Flowing Water",   WATER,        BLOCK_WATER | BLOCK_TRANSLUCENT, 0.0f),
	/*31*/ Cube("Flowing Water",   WATER,        BLOCK_WATER | BLOCK_TRANSLUCENT, 0.0f),
	/*32*/ Cube("Flowing Water",   WATER,        BLOCK_WATER | BLOCK_TRANSLUCENT, 0.0f),
	/*33*/ Cube("Flowing Water",   WATER,        BLOCK_WATER | BLOCK_TRANSLUCENT, 0.0f),
	/*34*/ Cube("Flowing Water",   WATER,        BLOCK_WATER | BLOCK_TRANSLUCENT, 0.0f),
	/*35*/ Cube("Falling Water",   WATER,        BLOCK_WATER | BLOCK_TRANSLUCENT, 0.0f),

	/*36*/ Cube("Snow",            SNOW),
	/*37*/ Cube("Ice",             ICE,          BLOCK_TRANSLUCENT | BLOCK_SOLID, 0.5f),
	/*38*/ Cube("Clay",            CLAY),
	/*39*/ Column("Sandstone",     SANDSTONE_TOP, SANDSTONE_BOTTOM, SANDSTONE_SIDES),
	/*40*/ Column("Cactus",        CACTUS_TOP,    CACTUS_TOP,       CACTUS_SIDES),

	/*41*/ Cross("Dead Bush",      DEAD_BUSH),
	/*42*/ Cross("Fern",           FERN,{ 0.45f, 0.78f, 0.28f, 1.0f }),
	/*43*/ Cross("Oxeye Daisy",    OXEYE_DAISY),
	/*44*/ Cross("Blue Orchid",    BLUE_ORCHID),
	/*45*/ Cross("Cornflower",     CORNFLOWER),
	/*46*/ Cross("Red Tulip",      RED_TULIP),
	/*47*/ Cross("Orange Tulip",   ORANGE_TULIP),
	/*48*/ Cross("White Tulip",    WHITE_TULIP),
	/*49*/ Cross("Pink Tulip",     PINK_TULIP),

	/*50*/ LogX("Spruce Log",      SPRUCE_LOG_TOP, SPRUCE_LOG_SIDE_2),
	/*51*/ LogY("Spruce Log",      SPRUCE_LOG_TOP, SPRUCE_LOG_SIDE_1),
	/*52*/ LogZ("Spruce Log",      SPRUCE_LOG_TOP, SPRUCE_LOG_SIDE_1, SPRUCE_LOG_SIDE_2),
	/*53*/ Cube("Spruce Leaves",   SPRUCE_LEAVES,  BLOCK_TRANSLUCENT | BLOCK_SOLID, 10000.0f),

	/*54*/ LogX("Birch Log",       BIRCH_LOG_TOP,  BIRCH_LOG_SIDE_2),
	/*55*/ LogY("Birch Log",       BIRCH_LOG_TOP,  BIRCH_LOG_SIDE_2),
	/*56*/ LogZ("Birch Log",       BIRCH_LOG_TOP,  BIRCH_LOG_SIDE_1,  BIRCH_LOG_SIDE_2),
	/*57*/ Cube("Birch Leaves",    BIRCH_LEAVES,   BLOCK_TRANSLUCENT | BLOCK_SOLID, 10000.0f),
};

static_assert(std::size(BLOCK_DEFS) == (size_t)BlockType::MAX_VALUE, "BlockType enum and BLOCK_DEFS[] out of sync");

const BlockDef& GetDef(BlockType t) noexcept
{
	assert(static_cast<uint8_t>(t) < static_cast<uint8_t>(BlockType::MAX_VALUE));
	return BLOCK_DEFS[(uint8_t)t];
}

bool IsCross(BlockType t) noexcept
{
	return GetDef(t).flags & BLOCK_CROSS;
}

bool IsOpaque(BlockType t) noexcept
{
	return GetDef(t).flags & BLOCK_OPAQUE;
}

bool IsTransparent(BlockType t) noexcept
{
	return GetDef(t).flags & BLOCK_TRANSPARENT;
}

bool IsSolid(BlockType t) noexcept
{
	return GetDef(t).flags & BLOCK_SOLID;
}

bool IsTranslucent(BlockType t) noexcept
{
	return GetDef(t).flags & BLOCK_TRANSLUCENT;
}

bool IsWater(BlockType t) noexcept
{
	return GetDef(t).flags & BLOCK_WATER;
}