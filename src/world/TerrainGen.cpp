#include "world/TerrainGen.h"
#include "world/Chunk.h"
#include "world/BlockType.h"

// The only stb_perlin user, so its implementation is compiled here.
#define STB_PERLIN_IMPLEMENTATION
#include "stb/stb_perlin.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <utility>              // std::unreachable

namespace
{
    // Noise fields
    static constexpr int SEA_LEVEL = 62;

    // Continentalness
    constexpr float CONT_FREQ = 1.0f / 1028.0f;     // huge continents/oceans
    constexpr int   CONT_OCT = 5;                   // high octaves = ragged coastlines

    // Erosion
    constexpr float EROS_FREQ = 1.0f / 512.0f;      // mountainous vs flat regions
    constexpr int   EROS_OCT = 4;

    // Peak and Valleys
    constexpr float PV_FREQ = 1.0f / 256.0f;
    constexpr int   PV_OCT = 4;                     // wiggly ridgelines and valley channels

    // Detailing
    constexpr float DETAIL_FREQ = 1.0f / 64.0f;      // small bumps so splines don't look like clay
    constexpr int   DETAIL_OCT = 4;
    constexpr float DETAIL_AMP = 4.0f;              // blocks, everywhere on land (sea floor gets a quarter)

    // Added only to peaks and mountainous terrain to make it jaggy, not applied to plains and low-lying rolling areas.
    constexpr float JAGGED_FREQ = 1.0f / 40.0f;
    constexpr int   JAGGED_OCT = 3;
    constexpr float JAGGED_AMP = 28.0f;             // blocks at full mountainness

    // 3D Density
    /* density = (offset - y) * squash + DENSITY_AMP * noise3D;  solid where density > 0.
       Same as: surface displaced vertically by up to DENSITY_AMP / squash blocks, but in 3D, so one
       column can cross zero several times = overhangs, arches, floating bits.
       squash >= 2.8 = stage-2 terrain with a little wobble; 0.5 = overhangs; 0.15 = madness
       3b: squash is per column, from m_squash (erosion), blended to SQUASH_SEA toward the sea. */
    constexpr float SQUASH_SEA = 4.0f;          // ocean + coast: calm, thin band, cheap; keeps the sea floor off bedrock
    constexpr float DENSITY_AMP = 16.0f;         // blocks of displacement at squash 1
    constexpr float DENSITY_FREQ = 1.0f / 96.0f;  // horizontal feature size of 3D noise
    constexpr float DENSITY_Y_FREQ = 1.0f / 48.0f;  // vertical; higher = more overhangs
    constexpr int   DENSITY_OCT = 3;

    // Coarse grid: noise sampled every CELL_XZ * CELL_Y * CELL_XZ blocks, trilinear in between
    // the samples; fine because the finest octave (1/24) still spans 3+ cells.
    // Grid is aligned to WORLD coords, so two chunks interpolate identical values on their shared face.
    constexpr int   CELL_XZ = 4;
    constexpr int   CELL_Y = 4;

    // Spreads narrow fBm output
    constexpr float SPREAD = 2.5f;

    constexpr int   DIRT_DEPTH = 3;
    constexpr int   BEACH_HEIGHT = 1;          // land up to SEA_LEVEL + this is sand
    constexpr float BEACH_CONT = 0.20f;        // sand only seaward of this C: lakes/rivers sit further inland, keep grass banks
    constexpr float BEACH_EROSION = 0.06f;     // sand only on worn-down (flat) coasts: about half of all coastline
    constexpr int   SHORE_DEPTH = 4;           // shallows this deep copy the shore type (sand/dirt/gravel), deeper = sand
    constexpr float STONY_EROSION = -0.4f;     // rugged coasts below this: bare stone shore, gravel seabeds
    constexpr int   STONE_LINE = 150;          // bare stone above this
    constexpr int   GRAVEL_DEPTH = 24;         // sea floor deeper than this below sea level is gravel
    constexpr int   CLIFF_SLOPE = 3;           // height step to a neighbor >= this = cliff, bare stone
    constexpr int   SNOW_LINE = 155;           // snow caps on ground above this at temperature 0 ...
    constexpr int   SNOWLINE_TEMP_FACTOR = 25; // ... this much lower at -1 (cold), higher at +1 (hot)
    constexpr int   CLAY_DEPTH = 2;            // lake and river beds deeper than this are clay

    constexpr float GRASS_FREQ = 1.0f / 96.0f;  // meadow size: dense and bare patches roughly 10 blocks across
    constexpr float FLOWER_FREQ = 1.0f / 48.0f; // flower patch size
    constexpr int   PLANT_OCT = 2;              // patches only, no fine detail needed
    constexpr float FLOWER_PATCH = 0.85f;       // |flower noise| above this = inside a patch; higher = fewer, smaller patches
    constexpr float FLOWER_DENSITY = 0.3f;      // chance a column inside a patch has flower
    constexpr float ORCHID_CHANCE = 0.08f;      // grass right by the water: share with a blue orchid
    constexpr float CACTUS_CHANCE = 0.006f;     // desert sand: share of columns with a cactus ...
    constexpr float DEAD_BUSH_CHANCE = 0.012f;  // ... and with a dead bush

    constexpr float CLIMATE_FREQ = 1.0f / 1024.0f;
    constexpr int   CLIMATE_OCT = 2;
    constexpr float BIOME_JITTER = 0.03f;       // per-column nudge: a border is a ragged band a few blocks wide
    constexpr float TUNDRA_T = -0.55f;          // colder than this: snowy tundra
    constexpr float TAIGA_T = -0.25f;           // colder than this: taiga
    constexpr float DESERT_T = 0.35f;           // hotter than this and drier than DESERT_H: desert
    constexpr float DESERT_H = -0.1f;
    constexpr float BIRCH_H = 0.5f;             // temperate and wetter than this: birch forest
    constexpr float FOREST_H = 0.1f;            // temperate and wetter than this: forest; else plains

    constexpr int   TREE_CELL = 5;                // world-space cell width/depth; at most one tree candidate per cell
    constexpr int   TREE_JITTER = TREE_CELL - 1;  // maximum positional offset within a cell, preventing fixed-grid tree placement
    // Offsets are [0, 3], leaving a one-block gap between adjacent cells.
    constexpr float FOREST_FREQ = 1.0f / 256.0f;  // forest size: a few hundred blocks
    constexpr int   FOREST_OCT = 3;               // ragged forest edges
    constexpr int   TREE_LINE = 130;              // no trees on ground at or above this
    constexpr int   OAK_BIRCH_TRUNK_MIN = 4;                // minimum height of oak/birch trunk
    constexpr int   LEAF_RADIUS = 2;              // widest canopy layer reaches this far from the trunk
    constexpr int   SPRUCE_MIN = 6;               // minimum height of spruce trunk
    static_assert(TREE_LINE <= STONE_LINE, "tree rule assumes ground below the tree line is grass");
    static_assert(SNOW_LINE - SNOWLINE_TEMP_FACTOR >= TREE_LINE, "snow caps must stay above the tree line");

    constexpr int   CAVE_ROOF = 5;            // solid blocks kept above caves under tree trunks and beaches; elsewhere caves may open
    constexpr int   CAVE_MIN_Y = 5;           // nothing carved below this: the bottom stays whole
    constexpr int   CAVE_FLOOR_FADE = 10;     // caves close over this many blocks above CAVE_MIN_Y: rounded floors, not a flat cut
    constexpr int   CAVE_CELL = 4;            // the vertical spacing between cave-grid nodes

    constexpr float CHEESE_FREQ = 1.0f / 80.0f;   // cavern size across
    constexpr float CHEESE_Y_FREQ = 1.0f / 40.0f; // half as tall as wide
    constexpr int   CHEESE_OCT = 2;
    constexpr float CHEESE_T_SURFACE = -1.0f;     // carve where cheese < threshold; -1 = never (Stretch clamps at -1)
    constexpr float CHEESE_T_DEEP = -0.9f;        // threshold CHEESE_DEPTH blocks below sea level: caverns grow downward
    constexpr float CHEESE_DEPTH = 40.0f;

    constexpr float SPAGHETTI_FREQ = 1.0f / 128.0f;     // tunnel bends this far apart; lower = tunnels further apart
    constexpr float SPAGHETTI_Y_FREQ = 1.0f / 80.0f;
    constexpr float SPAGHETTI_W = 0.04f;                // tunnel where |n1| < W and |n2| < W: wider = fatter and more tunnels
    constexpr float ENTRANCE_FREQ = 1.0f / 96.0f;       // entrances: spaghetti again, but only in the top ENTRANCE_DEPTH blocks
    constexpr float ENTRANCE_Y_FREQ = 1.0f / 192.0f;    // stretched in y: steep tunnels that dive from the surface
    constexpr float ENTRANCE_W = 0.05f;                 // wider = more entrances
    constexpr int   ENTRANCE_DEPTH = 40;                // how far under its column's top an entrance reaches (to meet the tunnels)
    constexpr int   ENTRANCE_FADE = 8;                  // it narrows to nothing over its last this-many blocks: no flat cut

    // Ores and gravel: blobs on a world-aligned 3D grid of cell x cell x cell cells. Each cell holds at most one
    // blob: the cell's hash rolls `chance`, puts the center somewhere in the cell and picks a radius.
    struct Blob
    {
        BlockType        block;
        TerrainGen::Salt salt;
        int              yMin, yMax;    // blob centers only in this range
        int              cell;          // grid spacing: one candidate per cell^3 blocks
        float            chance;        // share of cells that get a blob
        float            rMin, rMax;    // radius in blocks
    };

    // Each blob only replaces STONE, so where two overlap the earlier row wins: the order is part of the world.
    constexpr Blob BLOBS[] = {
        //      block                      salt             yMin  yMax  cell chance  rMin  rMax
        { BlockType::GRAVEL,      TerrainGen::Salt::Gravel,   5,   90,   16,  0.50f, 2.0f, 3.2f },
        { BlockType::COAL_ORE,    TerrainGen::Salt::Coal,     5,  130,    8,  0.30f, 1.5f, 2.2f },
        { BlockType::IRON_ORE,    TerrainGen::Salt::Iron,     5,   64,    8,  0.25f, 1.3f, 1.8f },
        { BlockType::GOLD_ORE,    TerrainGen::Salt::Gold,     5,   32,   10,  0.35f, 1.0f, 1.6f },
        { BlockType::DIAMOND_ORE, TerrainGen::Salt::Diamond,  5,   16,   10,  0.50f, 1.0f, 1.5f },
    };
    constexpr float BLOB_EDGE = 0.75f;  // the inner 75% of the radius is solid, the outer ring ragged



    // lowbias32 (Wellons): cheap integer hash with almost full avalanche.
    constexpr uint32_t Hash(uint32_t x)
    {
        x ^= x >> 16; x *= 0x7feb352dU;
        x ^= x >> 15; x *= 0x846ca68bU;
        x ^= x >> 16;
        return x;
    }

    /* stb's own seed param only shifts the first hash lookup by (seed & 255): seed 1 is seed 0 moved
     * one lattice cell in x, and different layers would be correlated. Instead, offset the sample point.
     * stb noise repeats every 256 lattice units, so an offset in [0, 256) reaches every distinct field
     * while keeping coordinates small (float precision stays good far from origin). */
    float SeedOffset(uint32_t seed, TerrainGen::Salt salt, uint32_t axis)
    {
        const uint32_t h = Hash(seed ^ Hash(static_cast<uint32_t>(salt) * 3U + axis));
        return float(h & 0xFFFFFFU) * (256.0f / 16777216.0f);
    }

    // White noise: 32 random bits per (seed, salt, x, z), no state.
    // Perlin is smooth, so neighbors would roll the same; plants and trees need every column (or cell) to roll on its own.
    uint32_t ColumnHash(uint32_t seed, uint32_t salt, int x, int z)
    {
        return Hash(seed ^ Hash(salt * 3U + 0x9E3779B9U) ^ Hash(uint32_t(x) ^ Hash(uint32_t(z))));
    }

    // Per-cell hash in 3D (ore and gravel blobs): the column hash with y mixed in.
    uint32_t CellHash(uint32_t seed, uint32_t salt, int x, int y, int z)
    {
        return Hash(ColumnHash(seed, salt, x, z) ^ Hash(uint32_t(y) * 0x85EBCA6BU));
    }

    // Turns a 32-bit hash into a random float between 0 and 1.
    float ToUnit(uint32_t h) { return float(h >> 8) * (1.0f / 16777216.0f); }

    // Per-column dice in [0, 1).
    float Random01(uint32_t seed, TerrainGen::Salt salt, int x, int z) { return ToUnit(ColumnHash(seed, static_cast<uint32_t>(salt), x, z)); }

    // Spread and clamp to -1 .. 1.
    float Stretch(float n) { return std::clamp(n * SPREAD, -1.0f, 1.0f); }

    // 0 at CAVE_MIN_Y .. 1 at CAVE_MIN_Y + CAVE_FLOOR_FADE: everything that carves is scaled down by this near the bottom.
    float CaveFloorFade(int y) { return std::clamp(float(y - CAVE_MIN_Y) / float(CAVE_FLOOR_FADE), 0.0f, 1.0f); }

    // Cheese carves where noise < this. Rare near sea level, wider deep down, closed at the floor.
    float CheeseThreshold(int y)
    {
        const float depth = std::clamp(float(SEA_LEVEL - y) / CHEESE_DEPTH, 0.0f, 1.0f);
        return CHEESE_T_SURFACE + (CHEESE_T_DEEP - CHEESE_T_SURFACE) * depth - (1.0f - CaveFloorFade(y));
    }

    /* Fold: | n | near 2 / 3 -> + 1 (peak), n near 0 -> - 1 (valley). Valleys follow the noise's zero contour,
     * a long winding line, not a blob: that's why valleys read as river channels.
     * (Minecraft calls the unfolded noise "weirdness" and reuses it for biome variants). */
    float FoldPeaksValleys(float n) { return 1.0f - std::abs(3.0f * std::abs(n) - 2.0f); }

    // Cold first, then hot and dry, then by humidity.
    TerrainGen::Biome PickBiome(float t, float h)
    {
        using Biome = TerrainGen::Biome;
        if (t < TUNDRA_T)                   return Biome::Tundra;
        if (t < TAIGA_T)                    return Biome::Taiga;
        if (t > DESERT_T && h < DESERT_H)   return Biome::Desert;
        if (h > BIRCH_H)                    return Biome::BirchForest;
        if (h > FOREST_H)                   return Biome::Forest;
        return Biome::Plains;
    }

    // Surface material from height, local steepness, continentalness, erosion and climate.
    // Beaches need all three of: ocean coast (low C), near sea level, flat worn-down land (high E).
    // Erosion varies over 500 blocks, so coasts alternate: long beaches, grass banks, stony shores.
    BlockType SurfaceBlock(int height, int slope, float cont, float erosion, const TerrainGen::Climate& climate)
    {
        constexpr int SEA = SEA_LEVEL;
        const bool oceanCoast = cont < BEACH_CONT;      // if C here is below this threshold, then this is definitely an ocean coast

        if (height < SEA)   // under water
        {
            const int depth = SEA - height;
            if (depth > GRAVEL_DEPTH)   return BlockType::GRAVEL;
            if (!oceanCoast)            return depth > CLAY_DEPTH ? BlockType::CLAY : BlockType::DIRT;  // lake / river bed
            if (depth > SHORE_DEPTH)    return BlockType::SAND;         // open sea floor
            if (erosion < STONY_EROSION) return BlockType::GRAVEL;      // shallows match the shore above
            return erosion > BEACH_EROSION ? BlockType::SAND : BlockType::DIRT;
        }

        // ----- Above sea level -----
        // Decide whether a coastal surface block is either sand or stone.
        if (oceanCoast && height <= SEA + BEACH_HEIGHT)
        {
            if (erosion < STONY_EROSION)                return BlockType::STONE;    // stony shore (rocky coastline)
            if (erosion > BEACH_EROSION && slope <= 1)  return BlockType::SAND;     // beach
        }

        // ----- Inland surface blocks -----
        const bool cliff = slope >= CLIFF_SLOPE;
        const int  snowLine = SNOW_LINE + int(std::lround(SNOWLINE_TEMP_FACTOR * climate.temperature));

        if (height >= snowLine && !cliff) 
            return BlockType::SNOW;         // snow caps, any biome due to high height

        // Desert: sand and sandstone just like grass and stone.
        if (climate.biome == TerrainGen::Biome::Desert && height < STONE_LINE)
            return cliff ? BlockType::SANDSTONE : BlockType::SAND;

        if (height >= STONE_LINE || cliff)
            return BlockType::STONE;

        if (climate.biome == TerrainGen::Biome::Tundra)
            return BlockType::SNOW;
        
        return BlockType::GRASS_BLOCK;
    }

    // Returns the block type that goes under the surface block, for a few blocks down.
    BlockType SubsurfaceBlock(BlockType surface, int height)
    {
        switch (surface)
        {
            case BlockType::GRASS_BLOCK: return BlockType::DIRT;
            case BlockType::SNOW:        return height >= STONE_LINE ? BlockType::STONE : BlockType::DIRT;   // snow caps sit on rock
            case BlockType::DIRT:
            case BlockType::CLAY:
            case BlockType::SAND:
            case BlockType::GRAVEL:      return surface;            // sand, gravel, clay and dirt are their own subsurface
            default:                     return BlockType::STONE;
        }
    }

    // Tree species per biome: how forested (added to the forest noise) and the birch share of the trees.
    struct TreeMix
    {
        float forestNoiseOffset;
        float birchShare;
        bool  hasSpruce;
    };

    TreeMix TreeMixOf(TerrainGen::Biome biome)
    {
        switch (biome)
        {
            case TerrainGen::Biome::Plains:      return {-0.35f, 0.1f, false };   // the odd lone oak
            case TerrainGen::Biome::Forest:      return { 0.10f, 0.3f, false };   // oak with some birch
            case TerrainGen::Biome::BirchForest: return { 0.10f, 1.0f, false };
            case TerrainGen::Biome::Taiga:       return { 0.00f, 0.0f,  true };
            case TerrainGen::Biome::Tundra:      return {-0.45f, 0.0f,  true };   // sparse spruce on snow
            default:                             return {-9.0f,  0.0f, false };   // desert: none
        }
    }
}

// ----- Noise2D -----
TerrainGen::Noise2D::Noise2D(uint32_t seed, TerrainGen::Salt salt)
    : ox(SeedOffset(seed, salt, 0)), oy(SeedOffset(seed, salt, 1)), oz(SeedOffset(seed, salt, 2)) {
}

// 2D field = horizontal slice of 3D Perlin at a seed-chosen y.
float TerrainGen::Noise2D::Sample(float x, float z) const
{
    return stb_perlin_noise3(x + ox, oy, z + oz, 0, 0, 0);
}

// Fractal sum, normalized back to [-1, 1] so octave/gain tweaks don't rescale the terrain.
float TerrainGen::Noise2D::Fbm(float x, float z, int octaves, float lacunarity, float gain) const
{
    float sum = 0.0f, amp = 1.0f, freq = 1.0f, norm = 0.0f;
    for (int i = 0; i < octaves; ++i)
    {
        sum += Sample(x * freq, z * freq) * amp;
        norm += amp;
        amp *= gain;
        freq *= lacunarity;
    }
    return sum / norm;
}

// Combines multiple octaves of noise to create sharp, ridge-like terrain features (refer: https://www.redblobgames.com/maps/terrain-from-noise/).
float TerrainGen::Noise2D::RidgedFbm(float x, float z, int octaves) const
{
    float sum = 0.0f, amp = 1.0f, freq = 1.0f, norm = 0.0f;
    for (int i = 0; i < octaves; ++i)
    {
        const float r = 1.0f - std::abs(Sample(x * freq, z * freq));
        sum += r * r * amp;
        norm += amp;
        amp *= 0.5f;
        freq *= 2.0f;
    }

    return sum / norm;
}

TerrainGen::Noise3D::Noise3D(uint32_t seed, TerrainGen::Salt salt)
    : ox(SeedOffset(seed, static_cast<TerrainGen::Salt>(salt), 0)), oy(SeedOffset(seed, static_cast<TerrainGen::Salt>(salt), 1)), oz(SeedOffset(seed, static_cast<TerrainGen::Salt>(salt), 2)) {
}

float TerrainGen::Noise3D::Fbm(float x, float y, float z, int octaves) const
{
    float sum = 0.0f, amp = 1.0f, freq = 1.0f, norm = 0.0f;
    for (int i = 0; i < octaves; ++i)
    {
        sum += stb_perlin_noise3(x * freq + ox, y * freq + oy, z * freq + oz, 0, 0, 0) * amp;
        norm += amp;
        amp *= 0.5f;
        freq *= 2.0f;
    }

    return sum / norm;
}

// ----- Splines ---------------
// Fritsch-Carlson monotone cubic Hermite. Plain Catmull-Rom overshoots near sharp steps
// (Kniberg's 0.3 -> 0.4 cliff): a coast would dip below the sea floor next to the step.
TerrainGen::Spline::Spline(std::initializer_list<glm::vec2> points) : m_points(points), m_tangents(points.size(), 0.0f)
{
    const std::size_t n = m_points.size();
    assert(n >= 2);

    std::vector<float> slope(n - 1);
    for (std::size_t i = 0; i + 1 < n; ++i)
    {
        assert(m_points[i + 1].x > m_points[i].x && "spline x must be strictly ascending");
        slope[i] = (m_points[i + 1].y - m_points[i].y) / (m_points[i + 1].x - m_points[i].x);
    }

    m_tangents[0] = slope[0];
    m_tangents[n - 1] = slope[n - 2];
    for (std::size_t i = 1; i + 1 < n; ++i)
    {
        if (slope[i - 1] * slope[i] <= 0.0f)    // local extremum or flat neighbor: zero tangent keeps the curve from overshooting it
            m_tangents[i] = 0.0f;
        else                                    // harmonic mean: tangent never exceeds 3x either neighboring slope (monotonicity bound)
            m_tangents[i] = 2.0f / (1.0f / slope[i - 1] + 1.0f / slope[i]);
    }
}

// Returns the interpolated Y-value of the spline for a given X-value.
float TerrainGen::Spline::Eval(float x) const
{
    if (x <= m_points.front().x) return m_points.front().y;
    if (x >= m_points.back().x)  return m_points.back().y;

    // Specs have < 10 points, do linear search.
    std::size_t i = 0;
    while (x > m_points[i + 1].x)
        ++i;

    const glm::vec2 p0 = m_points[i], p1 = m_points[i + 1];
    const float h = p1.x - p0.x;
    const float t = (x - p0.x) / h;
    const float t2 = t * t, t3 = t2 * t;

    return (2 * t3 - 3 * t2 + 1) * p0.y + (t3 - 2 * t2 + t) * h * m_tangents[i]
        + (-2 * t3 + 3 * t2) * p1.y + (t3 - t2) * h * m_tangents[i + 1];
}

// ----- TerrainGen -----
TerrainGen::TerrainGen(uint32_t seed)
    : m_seed(seed),
    m_continentalNoise(seed, Salt::Continental), m_erosionNoise(seed, Salt::Erosion),
    m_peaksValleysNoise(seed, Salt::PeaksValleys), m_detailNoise(seed, Salt::Height),
    m_jaggedNoise(seed, Salt::Jagged), m_grassNoise(seed, Salt::Grass),
    m_flowerNoise(seed, Salt::Flower), m_forestNoise(seed, Salt::Forest),
    m_temperatureNoise(seed, Salt::Temperature), m_humidityNoise(seed, Salt::Humidity),
    m_densityNoise(seed, Salt::Density), m_cheeseNoise(seed, Salt::Cheese),
    m_spaghettiNoise1(seed, Salt::Spaghetti1), m_spaghettiNoise2(seed, Salt::Spaghetti2),
    m_entranceNoise1(seed, Salt::Entrance1), m_entranceNoise2(seed, Salt::Entrance2),
    m_baseHeight({               // continentalness -> blocks
        { -1.00f,  6.0f },       // deep ocean trench
        { -0.60f,  20.0f },      // deep ocean
        { -0.35f,  30.0f },      // open ocean, ~30 deep
        { -0.18f,  42.0f },      // continental slope
        { -0.10f,  54.0f },      // shelf
        { -0.05f,  60.0f },      // shallows: short, the coast drops off quickly
        { 0.00f,  64.0f },       // coastline (sea = 62)
        { 0.25f,  70.0f },       // lowlands
        { 0.30f,  82.0f },       // Kniberg's step: jump onto a plateau...
        { 0.55f,  86.0f },       // ...that stays flat
        { 1.00f, 100.0f } }),    // far inland
    m_inland({                   // continentalness -> 0..1
        { -1.00f, 0.0f },
        { -0.10f, 0.0f },        // no mountains rising out of the sea
        { 0.10f, 0.5f },
        { 0.40f, 1.0f },
        { 1.00f, 1.0f } }),
    m_relief({                   // erosion -> amplitude in blocks
        { -1.00f, 95.0f },       // low erosion: big mountains
        { -0.50f, 60.0f },
        { -0.15f, 28.0f },
        { 0.25f, 10.0f },
        { 0.60f,  4.0f },
        { 1.00f,  2.0f } }),     // high erosion: flat no matter what
    m_peaksValleys({             // PV -> multiplier on relief
        { -1.00f, -0.55f },      // valley floor: cuts below base, under sea level = rivers/lakes
        { -0.40f, -0.10f },
        { 0.00f,  0.15f },
        { 0.40f,  0.55f },
        { 1.00f,  1.00f } }),    // summit
    m_squash({                   // erosion -> squash (3D density). Below ~2.8 overhangs become possible
        { -1.00f, 0.30f },       // low erosion: big mountains go mad
        { -0.50f, 0.45f },
        { -0.15f, 1.20f },       // hills: an occasional ledge
        { 0.25f, 3.00f },
        { 1.00f, 4.00f } }),     // flat regions: calm
    m_grassChance({              // grass noise -> chance of a grass plant per grass block
        { -1.00f, 0.00f },       // bare patches
        { -0.30f, 0.05f },
        { 0.30f, 0.30f },
        { 1.00f, 0.60f } }),     // lush meadow
    m_treeChance({               // forest noise -> chance per 5x5 cell
        { -1.00f, 0.00f },
        { -0.20f, 0.02f },       // open land: the odd lone tree
        { 0.20f, 0.25f },        // forest edge
        { 0.60f, 0.70f },
        { 1.00f, 0.90f } })      // dense forest
{
}

TerrainGen::ColumnInfo TerrainGen::SampleColumn(int wx, int wz) const
{
    const float fwx = float(wx), fwz = float(wz);

    ColumnInfo info{};
    const float continentalNoise = Stretch(m_continentalNoise.Fbm(fwx * CONT_FREQ, fwz * CONT_FREQ, CONT_OCT, 2.0f, 0.5f));
    const float erosionNoise     = Stretch(m_erosionNoise.Fbm(fwx * EROS_FREQ, fwz * EROS_FREQ, EROS_OCT, 2.0f, 0.5f));
    const float pvNoise          = Stretch(m_peaksValleysNoise.Fbm(fwx * PV_FREQ, fwz * PV_FREQ, PV_OCT, 2.0f, 0.5f));

    info.continentalness = continentalNoise;
    info.erosion = erosionNoise;
    info.peaksValleys = FoldPeaksValleys(pvNoise);

    const float base    = m_baseHeight.Eval(info.continentalness);
    const float inland  = m_inland.Eval(info.continentalness);
    const float erosion = m_relief.Eval(info.erosion);
    const float pv      = m_peaksValleys.Eval(info.peaksValleys);

    // Add small-scale detail to terrain
    const float detail = m_detailNoise.Fbm(fwx * DETAIL_FREQ, fwz * DETAIL_FREQ, DETAIL_OCT, 2.0f, 0.5f) * SPREAD * DETAIL_AMP * (0.25f + 0.75f * inland);
    const float relief = erosion * inland;      // only apply to inland features, this later gets multiplied by PV and added to the base height along with other parameters
    info.squash = SQUASH_SEA + (m_squash.Eval(info.erosion) - SQUASH_SEA) * inland;

    // Make jagged peaks
    // 0 on plains/coast, 1 on a low-erosion summit. Valleys (PV < 0) get none: keeps valley floors walkable.
    const float mountainness = std::clamp(erosion / 95.0f, 0.0f, 1.0f) * inland * std::max(info.peaksValleys, 0.0f);
    const float jagged = mountainness > 0.0f
        ? m_jaggedNoise.RidgedFbm(fwx * JAGGED_FREQ, fwz * JAGGED_FREQ, JAGGED_OCT) * JAGGED_AMP * mountainness
        : 0.0f;

    // Simplification of Minecraft's nested splines (each C point owning an E spline owning a PV spline):
    // here the three act independently and multiply. Enough to get oceans, plains, plateaus, ranges, valleys.
    info.offset = base + relief * pv + detail + jagged;
    info.height = std::clamp(int(std::floor(info.offset)), 1, CY - 2);

    return info;
}

// Determine ground cover (small plants and flowers) at a given world coordinate and biome. 
BlockType TerrainGen::GroundCover(int wx, int wz, Biome biome) const
{
    // Per biome: two flowers on the + side of the patch noise, two on the - side (AIR = none), the grass amount, and the share of ferns among the grass.
    struct Cover { BlockType flowers[4]; float grassScale, fernShare; };
    static constexpr Cover COVERS[] = {
        /* Plains */        { { BlockType::DANDELION,  BlockType::OXEYE_DAISY,  BlockType::ROSE,        BlockType::CORNFLOWER }, 1.0f, 0.0f },
        /* Forest */        { { BlockType::RED_TULIP,  BlockType::ORANGE_TULIP, BlockType::WHITE_TULIP, BlockType::PINK_TULIP }, 0.8f, 0.25f },
        /* BirchForest */   { { BlockType::OXEYE_DAISY, BlockType::DANDELION,   BlockType::ROSE,        BlockType::OXEYE_DAISY },0.8f, 0.1f },
        /* Taiga */         { { BlockType::CORNFLOWER, BlockType::AIR,          BlockType::AIR,         BlockType::AIR },        0.7f, 0.6f },
        /* Tundra */        { { BlockType::AIR,        BlockType::AIR,          BlockType::AIR,         BlockType::AIR },        0.0f, 0.0f },
        /* Desert */        { { BlockType::AIR,        BlockType::AIR,          BlockType::AIR,         BlockType::AIR },        0.0f, 0.0f },
    };

    static_assert(std::size(COVERS) == static_cast<std::size_t>(Biome::Desert) + 1, "one row per biome, in enum order");
    
    const Cover& cover = COVERS[static_cast<int>(biome)];

    const float fwx = float(wx), fwz = float(wz);

    // Generate a deterministic random value
    const float dice = Random01(m_seed, TerrainGen::Salt::PlantDice, wx, wz);

    // Inside a patch: the noise's sign picks a pair, the dice (rescaled to 0..1) picks one of the two.
    if (dice < FLOWER_DENSITY)
    {
        const float flower = Stretch(m_flowerNoise.Fbm(fwx * FLOWER_FREQ, fwz * FLOWER_FREQ, PLANT_OCT, 2.0f, 0.5f));
        if (std::abs(flower) > FLOWER_PATCH)
        {
            const BlockType pick = cover.flowers[(flower > 0.0f ? 0 : 2) + (dice < 0.5f * FLOWER_DENSITY ? 0 : 1)];
            if (pick != BlockType::AIR)
                return pick;
        }
    }

    const float grass = Stretch(m_grassNoise.Fbm(fwx * GRASS_FREQ, fwz * GRASS_FREQ, PLANT_OCT, 2.0f, 0.5f));
    if (dice >= m_grassChance.Eval(grass) * cover.grassScale)
        return BlockType::AIR;

    return ToUnit(Hash(ColumnHash(m_seed, static_cast<uint32_t>(Salt::PlantDice), wx, wz))) < cover.fernShare ? BlockType::FERN : BlockType::GRASS;
}

// Return the climate (temperature, humidity, biome) at a given world coordinate.
TerrainGen::Climate TerrainGen::ClimateAt(int wx, int wz) const
{
    const float fwx = float(wx), fwz = float(wz);

    // Generate a deterministic random hash and directly derive two features: top 24 bits for temperature, low 8 bits for humidity.
    const uint32_t h = ColumnHash(m_seed, static_cast<uint32_t>(Salt::BiomeJitter), wx, wz);
    const float jTemp = (ToUnit(h) - 0.5f) * 2.0f * BIOME_JITTER;
    const float jHumid = (float(h & 0xFFu) / 255.0f - 0.5f) * 2.0f * BIOME_JITTER;

    Climate c{};
    c.temperature = Stretch(m_temperatureNoise.Fbm(fwx * CLIMATE_FREQ, fwz * CLIMATE_FREQ, CLIMATE_OCT, 2.0f, 0.5f)) + jTemp;
    c.humidity    = Stretch(m_humidityNoise.Fbm(fwx * CLIMATE_FREQ, fwz * CLIMATE_FREQ, CLIMATE_OCT, 2.0f, 0.5f)) + jHumid;
    c.biome       = PickBiome(c.temperature, c.humidity);
    return c;
}

const char* TerrainGen::BiomeName(Biome biome) noexcept
{
    switch (biome)
    {
        case Biome::Plains:      return "Plains";
        case Biome::Forest:      return "Forest";
        case Biome::BirchForest: return "Birch forest";
        case Biome::Taiga:       return "Taiga";
        case Biome::Tundra:      return "Snowy tundra";
        case Biome::Desert:      return "Desert";
    }

    std::unreachable();
}

// Core and heart of terrain generation, independent of any other chunk. Generates the heightmap, surface blocks,
// and climate for a chunk at world coordinates using the noise functions and splines defined earlier. 
void TerrainGen::GenerateChunk(Chunk& chunk, glm::ivec2 chunkCoord) const
{
    // ---------- Initialization - calculate offsets, band, 3D noise, climate, etc. ----------
    
    // Heightmap with a B-column border, recomputed, not read from the neighbor, so chunks stay
    // thread-independent. Slope at the chunk edge needs 1, a neighbor's tree up to
    // Extra border columns provide the height and slope information needed
    // for neighboring trees whose leaves can extend into this chunk.
    // B = LEAF_RADIUS + 1, giving a 22x22 heightmap for a 16x16 chunk.
    constexpr int B = LEAF_RADIUS + 1;
    constexpr int W = CX + 2 * B, D = CZ + 2 * B;

    // World coords of the chunk's starting corner.
    const int baseX = chunkCoord.x * CX, baseZ = chunkCoord.y * CZ;

    // Noise can move the surface at most band = DENSITY_AMP / squash from offset (|n| <= 1 after Stretch).
    // Outside it the sign of density is known without sampling: that's what keeps calm columns cheap.
    float offset[W][D], squash[W][D], band[W][D];   // offset = expected terrain height, squash = erosion-dependent vertical density scaling, band = max vertical range where density noise can affect terrain
    Climate climate[W][D];                          // biome per column, border too: trees in the margin need theirs
    float cont[CX][CZ], erosion[CX][CZ];            // surface rule needs them; border columns only need offset
    float minY = 1e9f, maxY = -1e9f;                // lowest band bottom / highest band top in this chunk

    for (int x = 0; x < W; ++x)
        for (int z = 0; z < D; ++z)
        {
            const ColumnInfo col = SampleColumn(baseX + x - B, baseZ + z - B);
            climate[x][z] = ClimateAt(baseX + x - B, baseZ + z - B);
            offset[x][z] = col.offset;
            squash[x][z] = col.squash;
            band[x][z] = DENSITY_AMP / col.squash;

            if (x >= B && x < CX + B && z >= B && z < CZ + B)
            {
                cont[x - B][z - B] = col.continentalness;
                erosion[x - B][z - B] = col.erosion;
            }

            minY = std::min(minY, offset[x][z] - band[x][z]);
            maxY = std::max(maxY, offset[x][z] + band[x][z]);
        }


    // Vertical range that needs noise, snapped outward to grid rows.
    // Max vertical range that 3D noise can affect terrain, clamped to the world height range.
    const int yLo = std::clamp(int(std::floor(minY)), 1, CY - 1);
    const int yHi = std::clamp(int(std::ceil(maxY)), 1, CY - 1);

	/* Divide the vertical range into grids of CELL_XZ* CELL_Y* CELL_XZ, to reduce the number of Perlin noise calls.
     * 3D noise is the most expensive thing in the generator, so it's computed only at the corners of 4×4×4 cells and blended in between, instead of at every block.
     * As 3D density noise is slow, dividing into cells almost won't lose any original detail. */
    const int gy0 = yLo / CELL_Y;       // row at/or below lowest y anything will ask about
    const int gy1 = yHi / CELL_Y + 1;   // one row above the highest y
    const int GY = gy1 - gy0 + 1;       // number of rows
    assert(yLo <= yHi && "band range empty: minY/maxY not updated?");
    
    // Floor division used to handle negative world coords correctly.
    auto floorDiv = [](int a, int b) -> int {  return (a >= 0) ? a / b : -((-a + b - 1) / b); };

    // The node at or left of the leftmost block & one node to the right of the rightmost block, in X & Z.
    const int gx0 = floorDiv(baseX - B, CELL_XZ), gx1 = floorDiv(baseX + CX - 1 + B, CELL_XZ) + 1;
    const int gz0 = floorDiv(baseZ - B, CELL_XZ), gz1 = floorDiv(baseZ + CZ - 1 + B, CELL_XZ) + 1;
    const int GX = gx1 - gx0 + 1, GZ = gz1 - gz0 + 1;

    // In heap, not stack: up to 7*7*33 floats; web pthread stacks are small.
    std::vector<float> nodes(std::size_t(GX) * GY * GZ);
    auto node = [&](int ix, int iy, int iz) -> float& { return nodes[(std::size_t(ix) * GZ + iz) * GY + iy]; };

	// Go through every grid node in the bounding box, sample the 3D density noise, and store it. The noise is stretched to ~+-1.
    for (int ix = 0; ix < GX; ++ix)
        for (int iz = 0; iz < GZ; ++iz)
            for (int iy = 0; iy < GY; ++iy)
            {
                const float wx = float((gx0 + ix) * CELL_XZ);
                const float wy = float((gy0 + iy) * CELL_Y);
                const float wz = float((gz0 + iz) * CELL_XZ);
                // Stretch to ~+-1 like the 2D fields (raw fBm sits in ~+-0.4); the clamp also guarantees |n| <= 1,
                // which BAND relies on (trilinear of values in [-1, 1] stays in [-1, 1]).
                node(ix, iy, iz) = Stretch(m_densityNoise.Fbm(wx * DENSITY_FREQ, wy * DENSITY_Y_FREQ, wz * DENSITY_FREQ, DENSITY_OCT));
            }

    /* Determines whether a voxel (lx, y, lz) is solid or air.
     * Density noise is precomputed on a coarse 3D grid rather than at every voxel.
     * Trilinear interpolation estimates the density-noise value at the voxel using the eight surrounding grid-node samples. */
    auto isSolid = [&](int lx, int y, int lz) -> bool   // lx, lz in -B to CX (or) CZ - 1 + B (earlier -1 to 16)
    {
        // offset = expected terrain height, band = max vertical range where density noise can affect terrain.
        const float off = offset[lx + B][lz + B], b = band[lx + B][lz + B];

        if (y < off - b) return true;       // below off - b, the density is guaranteed to be +ve -> solid block
        if (y > off + b) return false;      // above off + b, the density is guaranteed to be -ve -> air block

        // World coords
        const int wx = baseX + lx, wz = baseZ + lz;

        // Grid coords
        const int cx = floorDiv(wx, CELL_XZ), cy = y / CELL_Y, cz = floorDiv(wz, CELL_XZ);

        // Interpolation coordinates - relative position of the voxel inside its density-grid cell.
        const float tx = float(wx - cx * CELL_XZ) / CELL_XZ, ty = float(y - cy * CELL_Y) / CELL_Y, tz = float(wz - cz * CELL_XZ) / CELL_XZ;

        // Array indices
        const int ix = cx - gx0, iy = cy - gy0, iz = cz - gz0;

        // Interpolates between two values
        auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };

        // Retrieve and interpolate 8 surrounding density samples.
        const float n00 = lerp(node(ix, iy,         iz), node(ix + 1, iy    ,     iz), tx);
        const float n10 = lerp(node(ix, iy + 1,     iz), node(ix + 1, iy + 1,     iz), tx);
        const float n01 = lerp(node(ix, iy,     iz + 1), node(ix + 1, iy    , iz + 1), tx);
        const float n11 = lerp(node(ix, iy + 1, iz + 1), node(ix + 1, iy + 1, iz + 1), tx);

        // Trilinear interpolation
        const float n = lerp(lerp(n00, n10, ty), lerp(n01, n11, ty), tz);

        return (off - float(y)) * squash[lx + B][lz + B] + DENSITY_AMP * n > 0.0f;
    };


    // Calculate the topmost solid voxel in every horizontal column (including extra border columns around the chunk).
    int top[W][D];
    for (int x = 0; x < W; ++x)
        for (int z = 0; z < D; ++z)
        {
            int y = std::min(CY - 2, int(std::ceil(offset[x][z] + band[x][z])));    // upper boundary of density-noise band
            while (y > 1 && !isSolid(x - B, y, z - B))  // search downward until we hit a solid block  
                --y;
            top[x][z] = y;
        }

    // Returns the topmost solid voxel at a given horizontal pos.
    auto topAt = [&](int lx, int lz) -> int { return top[lx + B][lz + B]; };

    // Returns (temp, humidity, biome) at a given horizontal pos.
    auto climateAt = [&](int lx, int lz) -> const Climate& { return climate[lx + B][lz + B]; };

    // Returns slope at this horizontal pos.
    auto slopeAt = [&](int lx, int lz) -> int
    {
        const int h = topAt(lx, lz);
        return std::max({ std::abs(h - topAt(lx - 1, lz)), std::abs(h - topAt(lx + 1, lz)),
                          std::abs(h - topAt(lx, lz - 1)), std::abs(h - topAt(lx, lz + 1)) });
    };

    // ---------- Trees (1) - determine tree loc, species, etc. ----------
    struct Tree {
        enum class Species : uint8_t
        {
            Oak,
            Birch,
            Spruce
        };

        int lx, lz, ground;
        uint32_t hash;
        Species species;
    };

    std::vector<Tree> trees;
    bool trunkAt[CX][CZ] = {};      // trunk pos, leaves ground around this trunk

    // Determine tree cells to examine (in a chunk).
    const int tcx0 = floorDiv(baseX - LEAF_RADIUS, TREE_CELL), tcx1 = floorDiv(baseX + CX - 1 + LEAF_RADIUS, TREE_CELL);
    const int tcz0 = floorDiv(baseZ - LEAF_RADIUS, TREE_CELL), tcz1 = floorDiv(baseZ + CZ - 1 + LEAF_RADIUS, TREE_CELL);

    for (int tcx = tcx0; tcx <= tcx1; ++tcx)
        for (int tcz = tcz0; tcz <= tcz1; ++tcz)
        {
            // One hash per cell: bits 0-1 and 4-5 jitter, bits 8-31 the dice.
            const uint32_t h = ColumnHash(m_seed, static_cast<uint32_t>(Salt::Tree), tcx, tcz);

            // Tree candidate's chunk-local X and Z coordinates, using its world-space tree cell and jitter.
            const int lx = tcx * TREE_CELL + int(h % TREE_JITTER) - baseX, lz = tcz * TREE_CELL + int((h >> 4) % TREE_JITTER) - baseZ;

            // After jittering up, the coord might reach outside the relevant canopy range, reject ones which are outside.
            if (lx < -LEAF_RADIUS || lx >= CX + LEAF_RADIUS || lz < -LEAF_RADIUS || lz >= CZ + LEAF_RADIUS)
                continue;

            // Forest probability
            const float forest = Stretch(
                m_forestNoise.Fbm(
                    float(baseX + lx) * FOREST_FREQ,
                    float(baseZ + lz) * FOREST_FREQ,
                    FOREST_OCT, 
                    2.0f, 
                    0.5f
                )
            );

            // Tree configuration for the current biome.
            const TreeMix mix = TreeMixOf(climateAt(lx, lz).biome);

            // Decide if the tree spawns using a probability distribution.
            if (ToUnit(h) >= m_treeChance.Eval(forest + mix.forestNoiseOffset))
                continue;

            const int ground = topAt(lx, lz);

            if (ground <= SEA_LEVEL + BEACH_HEIGHT || ground >= TREE_LINE || slopeAt(lx, lz) > 1)
                continue;

            // Species from a hash of its own, so it doesn't correlate with the jitter or the canopy bits.
            // Spruce first, then birch and oak.
            const Tree::Species species = mix.hasSpruce ? Tree::Species::Spruce
                : ToUnit(Hash(h ^ 0x5BD1E995U)) < mix.birchShare ? Tree::Species::Birch : Tree::Species::Oak;

            // (lx, lz) can be less than 0 or 16, later when trees are actually drawn, the leaves are drawn 
            // for trees which have their trunks outside the chunk border but have their leaves in this chunk.
            // Basically each chunk calculates the neighboring chunk trees (if they fall
            // within +/- B of chunk border) and draws only the leaves falling in this chunk.
            trees.push_back({ lx, lz, ground, h, species });

            if (lx >= 0 && lx < CX && lz >= 0 && lz < CZ)
                trunkAt[lx][lz] = true;
        }


    // ---------- Caves ----------
    
    // Determines how high caves are allowed to carve in a particular column.
    auto caveTopAt = [&](int x, int z) -> int
        {
            const int height = topAt(x, z);

            // Conditions for opening: should be above beach/sea-floor region, no tree trunks and not in a desert biome.
            const bool mayOpen = height > SEA_LEVEL + BEACH_HEIGHT
                && !trunkAt[x][z]
                && climateAt(x, z).biome != Biome::Desert;     // desert sand would hang over an opening

            // If not feasible, make the opening few blocks below so that the opening isn't visible outside.
            return mayOpen ? height : height - CAVE_ROOF;
        };

    // Determine the vertical extent of cave generation.
    int caveTopMax = 0;
    
    // Optimization: find the highest vertical position at which caves are permitted to carve in the chunk,
    // so that we don't need to generate cave noise above this height. This saves milliseconds.
    for (int x = 0; x < CX; ++x)
        for (int z = 0; z < CZ; ++z)
            caveTopMax = std::max(caveTopMax, caveTopAt(x, z));

    // Cave-grid indices corresponding to the chunk's starting world X/Z coordinates.
    const int cgx0 = floorDiv(baseX, CAVE_CELL), cgz0 = floorDiv(baseZ, CAVE_CELL);

    // Number of cave-grid nodes along X, Y, and Z in a chunk (+2 for interpolation padding).
    const int CGX = floorDiv(baseX + CX - 1, CAVE_CELL) - cgx0 + 2, CGY = std::max(caveTopMax, 0) / CAVE_CELL + 2, CGZ = floorDiv(baseZ + CZ - 1, CAVE_CELL) - cgz0 + 2;

    // Optimization: find the lowest terrain surface in a chunk.
    int lowestTopInChunk = CY;

    for (int x = 0; x < CX; ++x)
        for (int z = 0; z < CZ; ++z)
            lowestTopInChunk = std::min(lowestTopInChunk, topAt(x, z));

    // Lowest Y grid-node coordinate needed for surface entrance noise, with additional padding for trilinear interpolation.
    const int entranceMinY = lowestTopInChunk - ENTRANCE_DEPTH - CAVE_CELL;

    struct CaveNoiseSample
    {
        float cheese;

        // Two independent noise fields form two winding sheets in 3D, their intersection creates narrow, winding cave tunnels.
        float spaghetti1, spaghetti2, entrance1, entrance2;
    };

    std::vector<CaveNoiseSample> caveNoiseSamples(std::size_t(CGX) * CGY * CGZ);              // heap: up to 5*5*65 nodes

    auto caveNodeSample = [&](int ix, int iy, int iz) -> CaveNoiseSample&
    {
        return caveNoiseSamples[(std::size_t(ix) * CGZ + iz) * CGY + iy];
    };

    for (int ix = 0; ix < CGX; ++ix)
        for (int iz = 0; iz < CGZ; ++iz)
            for (int iy = 0; iy < CGY; ++iy)
            {
                const float wx = float((cgx0 + ix) * CAVE_CELL);
                const float wy = float(iy * CAVE_CELL);
                const float wz = float((cgz0 + iz) * CAVE_CELL);

                CaveNoiseSample& n = caveNodeSample(ix, iy, iz);

                // Cheese uses stretched noise for threshold-based cavern generation.
                n.cheese = Stretch(m_cheeseNoise.Fbm(wx * CHEESE_FREQ, wy * CHEESE_Y_FREQ, wz * CHEESE_FREQ, CHEESE_OCT));

                // Spaghetti & entrance caves use raw noise; caves form where both fields are near zero.
                n.spaghetti1  =     m_spaghettiNoise1.Fbm(wx * SPAGHETTI_FREQ, wy * SPAGHETTI_Y_FREQ, wz * SPAGHETTI_FREQ, 1);
                n.spaghetti2  =     m_spaghettiNoise2.Fbm(wx * SPAGHETTI_FREQ, wy * SPAGHETTI_Y_FREQ, wz * SPAGHETTI_FREQ, 1);
                const bool inBand = iy * CAVE_CELL >= entranceMinY;
                n.entrance1 = inBand ? m_entranceNoise1.Fbm(wx * ENTRANCE_FREQ, wy * ENTRANCE_Y_FREQ, wz * ENTRANCE_FREQ, 1) : 1.0f;
                n.entrance2 = inBand ? m_entranceNoise2.Fbm(wx * ENTRANCE_FREQ, wy * ENTRANCE_Y_FREQ, wz * ENTRANCE_FREQ, 1) : 1.0f;
            }

    // Optimization: coarse cave-cell rejection.
    // If a cell cannot possibly contain a cave, we skip the more expensive
    // per-voxel noise interpolation and cave tests for every voxel inside it.

    // Stores a flag for each cell between grid nodes, then do trilinear interpolation using
    // the grids we precomputed earlier to get the interpolated value - if it's inside a cave or not.
    std::vector<uint8_t> cellMayCave(std::size_t(CGX - 1) * (CGY - 1) * (CGZ - 1));

    auto cellIndex = [&](int ix, int iy, int iz) -> std::size_t
    {
        return (std::size_t(ix) * (CGZ - 1) + iz) * (CGY - 1) + iy;
    };

    for (int ix = 0; ix + 1 < CGX; ++ix)
        for (int iz = 0; iz + 1 < CGZ; ++iz)
            for (int iy = 0; iy + 1 < CGY; ++iy)
            {
                CaveNoiseSample minNoiseValue = caveNodeSample(ix, iy, iz);
                CaveNoiseSample maxNoiseValue = minNoiseValue;

                // Check all other neighbors to get min and max cave noise value, used for conservative cell rejection.
                for (int c = 1; c < 8; ++c)
                {
                    const CaveNoiseSample& n = caveNodeSample(ix + (c & 1), iy + (c >> 1 & 1), iz + (c >> 2));

                    minNoiseValue = { std::min(minNoiseValue.cheese,     n.cheese),
                                      std::min(minNoiseValue.spaghetti1, n.spaghetti1),
                                      std::min(minNoiseValue.spaghetti2, n.spaghetti2),
                                      std::min(minNoiseValue.entrance1,  n.entrance1),
                                      std::min(minNoiseValue.entrance2,  n.entrance2) };

                    maxNoiseValue = { std::max(maxNoiseValue.cheese,     n.cheese),
                                      std::max(maxNoiseValue.spaghetti1, n.spaghetti1),
                                      std::max(maxNoiseValue.spaghetti2, n.spaghetti2),
                                      std::max(maxNoiseValue.entrance1,  n.entrance1),
                                      std::max(maxNoiseValue.entrance2,  n.entrance2) };
                }

                // Maximum cheese-cave threshold across this cell's Y range.
                // Using the maximum gives a conservative test: if even the minimum cheese noise
                // is not below this threshold, no voxel in the cell can contain a cheese cave.
                float cheeseT = -1e9f;
                for (int y = iy * CAVE_CELL; y < (iy + 1) * CAVE_CELL; ++y)
                    cheeseT = std::max(cheeseT, CheeseThreshold(y));

                auto nearZero = [](float lo, float hi, float w) -> bool 
                {
                    return lo < w && hi > -w;
                };

                // true (1) means this cell may contain a cave but false (0) means it definitely does not contain a cave.
                cellMayCave[cellIndex(ix, iy, iz)] = minNoiseValue.cheese < cheeseT
                    || (nearZero(minNoiseValue.spaghetti1, maxNoiseValue.spaghetti1, SPAGHETTI_W) && nearZero(minNoiseValue.spaghetti2, maxNoiseValue.spaghetti2, SPAGHETTI_W))
                    || (nearZero(minNoiseValue.entrance1,  maxNoiseValue.entrance1,   ENTRANCE_W) && nearZero(minNoiseValue.entrance2,  maxNoiseValue.entrance2,  ENTRANCE_W));    // band/fade only narrow W: still exact
            }

    // Kniberg's cave kinds. Cheese: one field below a threshold = big round caverns.
    // Spaghetti: two fields BOTH near zero. Each "near zero" is a thin wavy sheet; two sheets cross in a
    // line, so the result is a winding tunnel. Entrances: the same, steep, only near the surface.
    auto isCave = [&](int lx, int y, int lz) -> bool    // lx, lz in 0 .. 15
        {
            const int wx = baseX + lx, wz = baseZ + lz;

            // Cave-cell grid coords
            const int cx = floorDiv(wx, CAVE_CELL), cz = floorDiv(wz, CAVE_CELL), cy = y / CAVE_CELL;

            // Fractional position of this coord inside the cell [0 .. 1].
            const float tx = float(wx - cx * CAVE_CELL) / CAVE_CELL, ty = float(y - cy * CAVE_CELL) / CAVE_CELL, tz = float(wz - cz * CAVE_CELL) / CAVE_CELL;

            // Convert to local grid indices
            const int ix = cx - cgx0, iy = cy, iz = cz - cgz0;

            // Reject cells which do not contain caves at all.
            if (!cellMayCave[cellIndex(ix, iy, iz)])
                return false;

            // Trilinear on all five fields at once.
            auto mix = [](const CaveNoiseSample& a, const CaveNoiseSample& b, float t) -> CaveNoiseSample
            {
                return { a.cheese + (b.cheese - a.cheese) * t,
                         a.spaghetti1 + (b.spaghetti1 - a.spaghetti1) * t,
                         a.spaghetti2 + (b.spaghetti2 - a.spaghetti2) * t,
                         a.entrance1 + (b.entrance1 - a.entrance1) * t,
                         a.entrance2 + (b.entrance2 - a.entrance2) * t
                };
            };

            // Perform trilinear interpolation
            const CaveNoiseSample lo = mix(mix(caveNodeSample(ix, iy, iz), caveNodeSample(ix + 1, iy, iz), tx),
                                           mix(caveNodeSample(ix, iy, iz + 1), caveNodeSample(ix + 1, iy, iz + 1), tx),
                                           tz);

            const CaveNoiseSample hi = mix(mix(caveNodeSample(ix, iy + 1, iz), caveNodeSample(ix + 1, iy + 1, iz), tx),
                                           mix(caveNodeSample(ix, iy + 1, iz + 1), caveNodeSample(ix + 1, iy + 1, iz + 1), tx),
                                           tz);

            const CaveNoiseSample n = mix(lo, hi, ty);

            // If the interpolated cheese value is below the threshold, this voxel belongs to a cavern.
            if (n.cheese < CheeseThreshold(y))
                return true;

            const float fade = CaveFloorFade(y);        // controls how strongly cave generation is allowed at different heights
            const float ws = SPAGHETTI_W * fade;        // effective width of the spaghetti cave

            // Calculate entrance width
            const float band = std::clamp(float(y - (topAt(lx, lz) - ENTRANCE_DEPTH)) / ENTRANCE_FADE, 0.0f, 1.0f);
            const float we = ENTRANCE_W * band * fade;

            // A voxel belongs to a cave if either: (1)  - Both spaghetti fields are sufficiently close to zero (2) - Both entrance fields are sufficiently close to zero.
            return (std::abs(n.spaghetti1) < ws && std::abs(n.spaghetti2) < ws) || (std::abs(n.entrance1) < we && std::abs(n.entrance2) < we);
        };

    // Generated water = density air at or below sea level. Cave air beside it (or under it) would flood
    // on load, so such blocks stay solid. Uses isSolid only, which works on border columns: both chunks
    // at a border make the same call. Water never flows up, so the block below doesn't matter.
    auto touchesWater = [&](int lx, int y, int lz) -> bool
    {
        if (y > SEA_LEVEL)
            return false;

        auto water = [&](int wx, int wy, int wz) -> bool
        { 
            return wy <= SEA_LEVEL && !isSolid(wx, wy, wz);
        };

        // Deliberately excludes the block below because water does not flow upwards.
        return water(lx - 1, y, lz) || water(lx + 1, y, lz) || water(lx, y, lz - 1) || water(lx, y, lz + 1) || water(lx, y + 1, lz);
    };

    // ---------- Fill ground and underground (caves), oceans, etc. ----------
    for (int x = 0; x < CX; ++x)
        for (int z = 0; z < CZ; ++z)
        {
            const int height = topAt(x, z);     // topmost solid voxel at this column
            const int slope = slopeAt(x, z);    // max slope difference with its 4 horizontal neighbors
            
            chunk.SetUnchecked(x, 0, z, BlockType::BEDROCK);  // y = 0 is always bedrock

            // Pass 1 + 2 fused, top-down. `depth` = solid blocks since the last air above: 0 = exposed
            // to air (surface), 1..DIRT_DEPTH = subsurface, deeper = stone. Undersides of overhangs have
            // air BELOW, not above, so they stay stone. Lower surfaces (ground under an arch) get the
            // same rule with slope 0.
            int depth = -1;               // tracks how many solid blocks that have been encountered since last exposure to air above
            BlockType subsurface = BlockType::STONE;
            const int caveTop = caveTopAt(x, z);

            for (int y = height; y >= 1; --y)
            {
                // Carve caves
                if (y >= CAVE_MIN_Y && y <= caveTop && isCave(x, y, z) && !touchesWater(x, y, z))
                {
                    depth = (depth < 0 || depth == 0x7fff) ? DIRT_DEPTH + 1 : depth + 1;
                    continue;
                }

                if (!isSolid(x, y, z))
                {
                    // Kniberg's water step: every air block below sea level is water. Also fills pockets under
                    // underwater overhangs, so physics doesn't flood them on load. Caves will need a smarter rule.
                    if (y <= SEA_LEVEL)
                        chunk.SetUnchecked(x, y, z, BlockType::WATER);

                    depth = 0x7fff;       // next solid below is a new exposed surface

                    continue;
                }

                if (depth < 0 || depth == 0x7fff)
                {
                    const BlockType surface = SurfaceBlock(
                        y,                          // height
                        (y == height) ? slope : 0,  // only topmost y gets a slope, else everything inside gets 0
                        cont[x][z],                 // continentalness
                        erosion[x][z],              // erosion
                        climateAt(x, z)             // temp, humidity, biome
                    );

                    subsurface = SubsurfaceBlock(surface, y);

                    chunk.SetUnchecked(x, y, z, surface);
                    depth = 1;
                }
                else
                {
                    // Sand rests on DIRT_DEPTH of sandstone: with the cave roof, sand never sits on air.
                    const bool isSandstone = 
                        subsurface == BlockType::SAND &&
                        depth > DIRT_DEPTH &&
                        depth <= 2 * DIRT_DEPTH;

                    chunk.SetUnchecked(
                        x, y, z, 
                        depth <= DIRT_DEPTH 
                                ? subsurface
                                : isSandstone ? BlockType::SANDSTONE : BlockType::STONE
                    );

                    ++depth;
                }
            }

            // Freeze the water surface in inland tundra biomes.
            const bool isFrozen = climateAt(x, z).biome == Biome::Tundra && cont[x][z] >= BEACH_CONT;

            for (int y = height + 1; y <= SEA_LEVEL; ++y)
                chunk.SetUnchecked(x, y, z, (isFrozen && y == SEA_LEVEL) ? BlockType::ICE : BlockType::WATER);
        }

    // ---------- Ores & Gravel ----------
    for (const Blob& blob : BLOBS)
    {
        const int maxRadius = int(std::ceil(blob.rMax));        // maximum possible radius, rounded up

        // Find all candidate cells that can affect this chunk.
        // X and Z ranges are expanded by reach to include blobs originating outside the chunk.
        const int cx0 = floorDiv(baseX - maxRadius, blob.cell), cx1 = floorDiv(baseX + CX - 1 + maxRadius, blob.cell);
        const int cz0 = floorDiv(baseZ - maxRadius, blob.cell), cz1 = floorDiv(baseZ + CZ - 1 + maxRadius, blob.cell);
        const int cy0 = blob.yMin / blob.cell, cy1 = blob.yMax / blob.cell;

        for (int cx = cx0; cx <= cx1; ++cx)
            for (int cz = cz0; cz <= cz1; ++cz)
                for (int cy = cy0; cy <= cy1; ++cy)
                {
                    // Generate a deterministic hash [0..1] from world seed, blob salt and cell x, y & z coords.
                    const uint32_t h = CellHash(m_seed, static_cast<uint32_t>(blob.salt), cx, cy, cz);

                    if (ToUnit(h) >= blob.chance)
                        continue;

                    // Center: jitter inside the cell from a second hash (local coords); radius from a third hash.
                    const uint32_t place = Hash(h);
                    
                    // Chunk-local coords of an ore/gravel blob, deterministically-randomly generated by hashing.
                    const int ox = cx * blob.cell + int(place % uint32_t(blob.cell)) - baseX;
                    const int oy = cy * blob.cell + int((place >> 8) % uint32_t(blob.cell));
                    const int oz = cz * blob.cell + int((place >> 16) % uint32_t(blob.cell)) - baseZ;

                    // Reject blob if cells are in permitted range but their centers are not.
                    if (oy < blob.yMin || oy > blob.yMax)
                        continue;

                    // Interpolate between rMin and rMax
                    const float r = blob.rMin + (blob.rMax - blob.rMin) * ToUnit(Hash(place));
                    const float inner = BLOB_EDGE * r;          // radius of blob's guaranteed solid core

                    // Iterate over blocks inside the blob's bounding volume.
                    for (int x = std::max(0, ox - maxRadius); x <= std::min(CX - 1, ox + maxRadius); ++x)
                        for (int z = std::max(0, oz - maxRadius); z <= std::min(CZ - 1, oz + maxRadius); ++z)
                            for (int y = std::max(1, oy - maxRadius); y <= std::min(CY - 2, oy + maxRadius); ++y)
                            {
                                // Distance from center, squared Euclidean distance.
                                const float d2 = float((x - ox) * (x - ox) + (y - oy) * (y - oy) + (z - oz) * (z - oz));
                                
                                // Only stone can be replaced - this is to ensure that ore formation doesn't remove other blocks or ores.
                                // This makes the possibility of two/more ores overlapping.
                                if (d2 > r * r || chunk.GetUnchecked(x, y, z) != BlockType::STONE)
                                    continue;

                                // Make the blob's edge ragged, else every blob will be a smooth sphere.
                                // Obviously, make this deterministically random using seed hashes.
                                if (d2 > inner * inner)
                                {
                                    const float dice = ToUnit(CellHash(m_seed, static_cast<uint32_t>(Salt::BlobEdge), baseX + x, y, baseZ + z));
                                    const float edge = r * (BLOB_EDGE + (1.0f - BLOB_EDGE) * dice);

                                    if (d2 > edge * edge)
                                        continue;
                                }

                                chunk.SetUnchecked(x, y, z, blob.block);
                            }
                }
    }

    // ---------- Trees (2) - Spawn trees ----------

    // Only blocks inside this chunk are written: the neighbor finds the same trees from the same 
    // hashes and writes its part, so the halves meet without either chunk reading the other chunk.
    for (const Tree& tree : trees)
    {
        const int lx = tree.lx, lz = tree.lz;
        const int ground = tree.ground;

        const bool isTrunkHere = lx >= 0 && lx < CX && lz >= 0 && lz < CZ;

        const uint32_t shape = Hash(tree.hash);

        BlockType leaves;
        BlockType log;

        switch (tree.species)
        {
        case Tree::Species::Spruce:
            leaves = BlockType::SPRUCE_LEAVES;
            log = BlockType::SPRUCE_LOG_Y;
            break;
        case Tree::Species::Birch:
            leaves = BlockType::BIRCH_LEAVES;
            log = BlockType::BIRCH_LOG_Y;
            break;
        case Tree::Species::Oak:
            leaves = BlockType::OAK_LEAVES;
            log = BlockType::OAK_LOG_Y;
            break;
        default:
            std::unreachable();
        }

        // Leaves only fill air: never into terrain, never over another tree's log, only this chunk's part.
        auto spawnLeaf = [&](int x, int y, int z)
        {
            if (x >= 0 && x < CX && z >= 0 && z < CZ && y < CY && chunk.GetUnchecked(x, y, z) == BlockType::AIR)
                chunk.SetUnchecked(x, y, z, leaves);
        };

        int yTop;
        if (tree.species == Tree::Species::Spruce)
        {
            // Spruce: tall, tapered canopy with alternating radius-2 and radius-1 rings.
            // The bottom ring forms the skirt; the top two rings use radius 1, with a single leaf at the peak.
            // Radius-2 rings omit their corners to create a rounded shape.
            // Maximum radius is LEAF_RADIUS, matching the allocated margin B.
            yTop = ground + SPRUCE_MIN + int(shape % 4);
            const int bottom = ground + 2;          // bottom of the canopy
            spawnLeaf(lx, yTop + 1, lz);            // place a leaf at the very top

            for (int y = yTop; y >= bottom; --y)
            {
                const int k = yTop - y;             // distance from tree top
                const int r = (k >= 2 && (y - bottom) % 2 == 0) ? 2 : 1;
                for (int dx = -r; dx <= r; ++dx)
                    for (int dz = -r; dz <= r; ++dz)
                    {
                        const bool corner = std::abs(dx) == r && std::abs(dz) == r;
                        if (corner && (r == 2 || k == 0))
                            continue;

                        spawnLeaf(lx + dx, y, lz + dz);
                    }
            }
        }
        else
        {
            // Oak and birch: 4–6 log trunks (birch grows taller).
            // Canopy has two radius-2 layers below the trunk top, a radius-1 layer at trunk height,
            // and a plus-shaped top. Each corner is independently kept or removed using a second hash.
            yTop = ground + OAK_BIRCH_TRUNK_MIN + int(shape % 3) + (tree.species == Tree::Species::Birch ? 1 : 0);  // oak: 4-6, birch: 5-7 blocks
            for (int dy = -2; dy <= 1; ++dy)
            {
                const int r = (dy < 0) ? LEAF_RADIUS : 1;
                for (int dx = -r; dx <= r; ++dx)
                    for (int dz = -r; dz <= r; ++dz)
                    {
                        const bool corner = std::abs(dx) == r && std::abs(dz) == r;
                        const int bit = 8 + (dy + 2) * 4 + (dx > 0) * 2 + (dz > 0);
                        if (corner && (dy == 1 || (shape >> bit & 1U)))
                            continue;

                        spawnLeaf(lx + dx, yTop + dy, lz + dz);
                    }
            }
        }

        // Only write trunk if it belongs to this chunk.
        if (!isTrunkHere)
            continue;

        // Logs always win (over a neighbor's leaves too): the result doesn't depend on which tree came first.
        for (int y = ground + 1; y <= yTop; ++y)
            chunk.SetUnchecked(lx, y, lz, log);

        chunk.SetUnchecked(lx, ground, lz, BlockType::DIRT);    // no grass under a trunk
    }

    // ---------- Decoration (grass, ferns, flowers, cacti & deadbushes ----------

    // Iterate over every column
    for (int x = 0; x < CX; ++x)
        for (int z = 0; z < CZ; ++z)
        {
            const int y = topAt(x, z);      // topmost terrain block
            if (y + 1 >= CY || chunk.GetUnchecked(x, y + 1, z) != BlockType::AIR)
                continue;                   // check bounds and free space

            const Biome biome = climateAt(x, z).biome;
            const BlockType groundBlock = chunk.GetUnchecked(x, y, z);
            const int wx = baseX + x, wz = baseZ + z;       // world coords

            if (groundBlock == BlockType::GRASS_BLOCK)
            {
                // Blue orchids by the water: a 4-neighbor column under sea level means a lake, river or sea nearby.
                // Other flowers don't have this rule so they're right away implemented in GroundCover().
                const bool byWater = y <= SEA_LEVEL + 2 && 
                                     std::min({ topAt(x - 1, z),    // at least one horizontal neighbor must have terrain below sea level
                                                topAt(x + 1, z),    
                                                topAt(x, z - 1),
                                                topAt(x, z + 1)
                                     }) < SEA_LEVEL;

                if (byWater && biome != Biome::Taiga && Random01(m_seed, Salt::PlantDice, wx, wz) < ORCHID_CHANCE)
                {
                    chunk.SetUnchecked(x, y + 1, z, BlockType::BLUE_ORCHID);
                    continue;
                }

                const BlockType cover = GroundCover(wx, wz, biome);
                if (cover != BlockType::AIR)
                    chunk.SetUnchecked(x, y + 1, z, cover);
            }
            else if (groundBlock == BlockType::SAND && biome == Biome::Desert && y > SEA_LEVEL + BEACH_HEIGHT)
            {
                // Cactus: its 4 neighbors carry no plant (checks their dice, so both chunks agree at a border)
                // and are no higher, so its sides touch air. Grows up only through air (a desert-edge oak can overhang).

                // Once again: a deterministic random value.
                const float dice = Random01(m_seed, Salt::PlantDice, wx, wz);

                auto planted = [&](int ax, int az) -> bool
                { 
                    return Random01(m_seed, Salt::PlantDice, ax, az) < CACTUS_CHANCE + DEAD_BUSH_CHANCE;
                };

                // Try placing cactus - no neighboring plant candidates and neighboring terrain must not be higher.
                if (dice < CACTUS_CHANCE)
                {
                    const bool clear = 
                        !planted(wx - 1, wz) &&
                        !planted(wx + 1, wz) &&
                        !planted(wx, wz - 1) &&
                        !planted(wx, wz + 1) &&
                        std::max({ 
                                topAt(x - 1, z),
                                topAt(x + 1, z),
                                topAt(x, z - 1),
                                topAt(x, z + 1)
                            }) <= y;

                    if (!clear)
                        continue;

                    const int tall = 1 + int(Hash(ColumnHash(m_seed, static_cast<uint32_t>(Salt::PlantDice), wx, wz)) % 3);

                    // Stop when tall is reached OR world ceiling is touched OR non-air block obstructs growth.
                    for (int k = 1; k <= tall && y + k < CY && chunk.GetUnchecked(x, y + k, z) == BlockType::AIR; ++k)
                        chunk.SetUnchecked(x, y + k, z, BlockType::CACTUS);
                }

                // Try placing deadbush
                else if (dice < CACTUS_CHANCE + DEAD_BUSH_CHANCE)
                    chunk.SetUnchecked(x, y + 1, z, BlockType::DEAD_BUSH);
            }
        }
}
