#include "world/TerrainGen.h"
#include "world/Chunk.h"
#include "world/BlockType.h"

#include "stb/stb_perlin.h"     // header only: STB_PERLIN_IMPLEMENTATION lives in World.cpp

#include <algorithm>
#include <cassert>
#include <cmath>

namespace
{
    // Noise fields
    // Continentialness
    constexpr float CONT_FREQ = 1.0f / 1028.0f;     // huge continents/oceans
    constexpr int   CONT_OCT = 5;                   // high octaves = ragged coastlines

    // Erosion
    constexpr float EROS_FREQ = 1.0f / 512.0f;      // mountainous vs flat regions
    constexpr int   EROS_OCT = 4;

    // Peak and Valleys
    constexpr float PV_FREQ = 1.0f / 256.0f;
    constexpr int   PV_OCT = 4;                     // wiggly ridgelines and valley channels
    constexpr bool  PV_FOLD = true;                 // false = raw noise as PV: valleys become round basins, no channels

    // Detailing
    constexpr float DETAIL_FREQ = 1.0f / 64.0f;     // small bumps so splines don't look like clay
    constexpr int   DETAIL_OCT = 4;
    constexpr float DETAIL_AMP = 4.0f;              // blocks, everywhere on land (sea floor gets a quarter)

    // Added only to peaks and mountainous terrain to make it jaggy, not applied to plains and low-lying rolling areas
    constexpr float JAGGED_FREQ = 1.0f / 40.0f;
    constexpr int   JAGGED_OCT = 3;
    constexpr float JAGGED_AMP = 28.0f;             // blocks at full mountainness

    // ----- 3D Density -----
    /* density = (offset - y) * squash + DENSITY_AMP * noise3D;  solid where density > 0.
       Same as: surface displaced vertically by up to DENSITY_AMP / squash blocks, but in 3D, so one
       column can cross zero several times = overhangs, arches, floating bits
       squash >= 2.8 = stage-2 terrain with a little wobble; 0.5 = overhangs; 0.15 = madness
       3b: squash is per column, from m_squash (erosion), blended to SQUASH_SEA toward the sea */
    constexpr float SQUASH_SEA = 4.0f;              // ocean + coast: calm, thin band, cheap; keeps the sea floor off bedrock
    constexpr float DENSITY_AMP = 16.0f;            // blocks of displacement at squash 1
    constexpr float DENSITY_FREQ = 1.0f / 96.0f;    // horizontal feature size of 3D noise
    constexpr float DENSITY_Y_FREQ = 1.0f / 48.0f;  // vertical; higher = more overhangs
    constexpr int   DENSITY_OCT = 3;

    // Coarse grid: noise sampled every CELL_XZ * CELL_Y * CELL_XZ blocks, trilinear in between
    // ~1/128 of the samples; fine because the finest octave (1/24) still spans 3+ cells
    // Grid is aligned to WORLD coords, so two chunks interpolate identical values on their shared face
    constexpr int   CELL_XZ = 4;
    constexpr int   CELL_Y = 4;

    // Spreads narrow fBm output
    constexpr float SPREAD = 2.5f;

    // Surface constants
    constexpr int   DIRT_DEPTH = 3;
    constexpr int   BEACH_HEIGHT = 1;               // land up to SEA_LEVEL + this is sand
    constexpr float BEACH_CONT = 0.20f;             // sand only seaward of this C: lakes/rivers sit further inland, keep grass banks
    constexpr float BEACH_EROSION = 0.06f;          // sand only on worn-down (flat) coasts: about half of all coastline
    constexpr int   SHORE_DEPTH = 4;                // shallows this deep copy the shore type (sand/dirt/gravel), deeper = sand
    constexpr float STONY_EROSION = -0.4f;          // rugged coasts below this: bare stone shore, gravel shallows
    constexpr int   STONE_LINE = 150;               // bare stone above this
    constexpr int   GRAVEL_DEPTH = 24;              // sea floor deeper than this below sea level is gravel
    constexpr int   CLIFF_SLOPE = 3;                // height step to a neighbour >= this = cliff, bare stone
    constexpr bool  DEBUG_AXES = true;              // brick line along world x = 0 / z = 0

    // Salts: one per noise layer so layers never share a field. Never renumber (changes every world)
    constexpr uint32_t SALT_HEIGHT        = 1;      // detail layer
    constexpr uint32_t SALT_CONTINENTAL   = 2;
    constexpr uint32_t SALT_EROSION       = 3;
    constexpr uint32_t SALT_PEAKS_VALLEYS = 4;
    constexpr uint32_t SALT_JAGGED        = 5;
    constexpr uint32_t SALT_DENSITY       = 6;

    // lowbias32 (Wellons): cheap integer hash with full avalanche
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
     * while keeping coordinates small (float precision stays good far from origin) */
    float SeedOffset(uint32_t seed, uint32_t salt, uint32_t axis)
    {
        const uint32_t h = Hash(seed ^ Hash(salt * 3U + axis));
        return float(h & 0xFFFFFFU) * (256.0f / 16777216.0f);
    }
    // Spread and clamp
    float Stretch(float n) { return std::clamp(n * SPREAD, -1.0f, 1.0f); }

    /* Fold: | n | near 2 / 3 -> + 1 (peak), n near 0 -> - 1 (valley).Valleys follow the noise's zero contour,
     * a long winding line, not a blob: that's why valleys read as river channels.
     * (Minecraft calls the unfolded noise "weirdness" and reuses it for biome variants) */
    float FoldPeaksValleys(float n) { return 1.0f - std::abs(3.0f * std::abs(n) - 2.0f); }

    // Surface material from height, local steepness, continentalness and erosion
    // Beaches need all three of: ocean coast (low C), near sea level, flat worn-down land (high E)
    // Erosion varies over ~500 blocks, so coasts alternate: long beaches, grass banks, stony shores
    // Biomes will replace this
    BlockType SurfaceBlock(int height, int slope, float cont, float erosion)
    {
        constexpr int SEA = TerrainGen::SEA_LEVEL;
        const bool oceanCoast = cont < BEACH_CONT;

        if (height < SEA)   // under water
        {
            const int depth = SEA - height;
            if (depth > GRAVEL_DEPTH)   return BlockType::GRAVEL;
            if (!oceanCoast)            return BlockType::DIRT;         // lake / river bed
            if (depth > SHORE_DEPTH)    return BlockType::SAND;         // open sea floor
            if (erosion < STONY_EROSION) return BlockType::GRAVEL;      // shallows match the shore above
            return erosion > BEACH_EROSION ? BlockType::SAND : BlockType::DIRT;
        }

        if (oceanCoast && height <= SEA + BEACH_HEIGHT)
        {
            if (erosion < STONY_EROSION)                return BlockType::STONE;    // stony shore
            if (erosion > BEACH_EROSION && slope <= 1)  return BlockType::SAND;     // beach
        }

        if (height >= STONE_LINE || slope >= CLIFF_SLOPE)   return BlockType::STONE;
        return BlockType::GRASS_BLOCK;
    }

    // Block below surface
    BlockType SubsurfaceBlock(BlockType surface)
    {
        switch (surface)
        {
        case BlockType::GRASS_BLOCK: return BlockType::DIRT;
        case BlockType::DIRT:
        case BlockType::SAND:
        case BlockType::GRAVEL:      return surface;
        default:                     return BlockType::STONE;
        }
    }
}

// ----- Noise2D -----
TerrainGen::Noise2D::Noise2D(uint32_t seed, uint32_t salt)
    : ox(SeedOffset(seed, salt, 0)), oy(SeedOffset(seed, salt, 1)), oz(SeedOffset(seed, salt, 2)) {
}

// 2D field = horizontal slice of 3D Perlin at a seed-chosen y
float TerrainGen::Noise2D::Sample(float x, float z) const
{
    return stb_perlin_noise3(x + ox, oy, z + oz, 0, 0, 0);
}

// Fractal sum, normalized back to [-1, 1] so octave/gain tweaks don't rescale the terrain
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

// Ridged multifractal-lite: 1 - |n| per octave, squared to sharpen crests, outputs 0..1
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

TerrainGen::Noise3D::Noise3D(uint32_t seed, uint32_t salt)
    : ox(SeedOffset(seed, salt, 0)), oy(SeedOffset(seed, salt, 1)), oz(SeedOffset(seed, salt, 2)) {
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
// (Kniberg's 0.3 -> 0.4 cliff): a coast would dip below the sea floor next to the step
TerrainGen::Spline::Spline(std::initializer_list<glm::vec2> points) : m_points(points), m_tangents(points.size(), 0.0f)
{
    const size_t n = m_points.size();
    assert(n >= 2);

    std::vector<float> slope(n - 1);
    for (size_t i = 0; i + 1 < n; ++i)
    {
        assert(m_points[i + 1].x > m_points[i].x && "spline x must be strictly ascending");
        slope[i] = (m_points[i + 1].y - m_points[i].y) / (m_points[i + 1].x - m_points[i].x);
    }

    m_tangents[0] = slope[0];
    m_tangents[n - 1] = slope[n - 2];
    for (size_t i = 1; i + 1 < n; ++i)
    {
        if (slope[i - 1] * slope[i] <= 0.0f)    // Local extremum or flat neighbour: zero tangent keeps the curve from overshooting it
            m_tangents[i] = 0.0f;
        else                                    // Harmonic mean: tangent never exceeds 3x either neighbouring slope (monotonicity bound)
            m_tangents[i] = 2.0f / (1.0f / slope[i - 1] + 1.0f / slope[i]);
    }
}

float TerrainGen::Spline::Eval(float x) const
{
    if (x <= m_points.front().x) return m_points.front().y;
    if (x >= m_points.back().x)  return m_points.back().y;

    // Specs have < 10 points, do linear search
    size_t i = 0;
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
// The splines ARE the knobs: move the dots, rebuild, delete saves/, fly.
// x = noise value (-1..1). y = see member comment in TerrainGen.h
TerrainGen::TerrainGen(uint32_t seed)
    : m_seed(seed)
    , m_continentalNoise(seed, SALT_CONTINENTAL), m_erosionNoise(seed, SALT_EROSION), m_peaksValleysNoise(seed, SALT_PEAKS_VALLEYS) , m_detailNoise(seed, SALT_HEIGHT), m_jaggedNoise(seed, SALT_JAGGED), m_densityNoise(seed, SALT_DENSITY)
    , m_baseHeight({            // continentalness -> blocks
        {-1.00f,  6.0f },       // deep ocean trench
        {-0.60f,  20.0f },      // deep ocean
        {-0.35f,  30.0f },      // open ocean, ~30 deep
        {-0.18f,  42.0f },      // continental slope
        {-0.10f,  54.0f },      // shelf
        {-0.05f,  60.0f },      // shallows: short, the coast drops off quickly
        { 0.00f,  64.0f },      // coastline (sea = 62)
        { 0.25f,  70.0f },      // lowlands
        { 0.30f,  82.0f },      // Kniberg's step: jump onto a plateau...
        { 0.55f,  86.0f },      // ...that stays flat
        { 1.00f, 100.0f } }),   // far inland
    m_inland({                  // continentalness -> 0..1
        {-1.00f, 0.0f },
        {-0.10f, 0.0f },        // no mountains rising out of the sea
        { 0.10f, 0.5f },
        { 0.40f, 1.0f },
        { 1.00f, 1.0f } }),
    m_relief({                  // erosion -> amplitude in blocks
        {-1.00f, 95.0f },       // low erosion: big mountains
        {-0.50f, 60.0f },
        {-0.15f, 28.0f },
        { 0.25f, 10.0f },
        { 0.60f,  4.0f },
        { 1.00f,  2.0f } }),    // high erosion: flat no matter what
    m_peaksValleys({            // PV -> multiplier on relief
        {-1.00f, -0.55f },      // valley floor: cuts below base, under sea level = rivers/lakes
        {-0.40f, -0.10f },
        { 0.00f,  0.15f },
        { 0.40f,  0.55f },
        { 1.00f,  1.00f } }),   // summit
    m_squash({                  // erosion -> squash (3D density). Below ~2.8 overhangs become possible
        {-1.00f, 0.30f },       // low erosion: big mountains go mad
        {-0.50f, 0.45f },
        {-0.15f, 1.20f },       // hills: an occasional ledge
        { 0.25f, 3.00f },
        { 1.00f, 4.00f } })     // flat regions: calm
{}

TerrainGen::ColumnInfo TerrainGen::SampleColumn(int wx, int wz) const
{
    const float fwx = float(wx), fwz = float(wz);

    ColumnInfo info{};
    const float continentalNoise = Stretch(m_continentalNoise .Fbm(fwx * CONT_FREQ, fwz * CONT_FREQ, CONT_OCT, 2.0f, 0.5f));
    const float erosionNoise     = Stretch(m_erosionNoise     .Fbm(fwx * EROS_FREQ, fwz * EROS_FREQ, EROS_OCT, 2.0f, 0.5f));
    const float pvNoise          = Stretch(m_peaksValleysNoise.Fbm(fwx * PV_FREQ,   fwz * PV_FREQ,   PV_OCT,   2.0f, 0.5f));

    info.continentalness = continentalNoise;
    info.erosion         = erosionNoise;
    info.peaksValleys    = PV_FOLD ? FoldPeaksValleys(pvNoise) : pvNoise;

    const float base     = m_baseHeight  .Eval(info.continentalness);
    const float inland   = m_inland      .Eval(info.continentalness);
    const float erosion  = m_relief      .Eval(info.erosion);
    const float pv       = m_peaksValleys.Eval(info.peaksValleys);

    const float detail   = m_detailNoise.Fbm(fwx * DETAIL_FREQ, fwz * DETAIL_FREQ, DETAIL_OCT, 2.0f, 0.5f) * SPREAD * DETAIL_AMP * (0.25f + 0.75f * inland);
    const float relief   = erosion * inland;
    info.squash = SQUASH_SEA + (m_squash.Eval(info.erosion) - SQUASH_SEA) * inland;

    // Make jagged peaks
    // 0 on plains/coast, 1 on a low-erosion summit. Valleys (PV < 0) get none: keeps valley floors walkable
    const float mountainness = std::clamp(erosion / 95.0f, 0.0f, 1.0f) * inland * std::max(info.peaksValleys, 0.0f);
    const float jagged = mountainness > 0.0f   // skips 3 samples for most columns
        ? m_jaggedNoise.RidgedFbm(fwx * JAGGED_FREQ, fwz * JAGGED_FREQ, JAGGED_OCT) * JAGGED_AMP * mountainness
        : 0.0f;

    // Simplification of Minecraft's nested splines (each C point owning an E spline owning a PV spline):
    // here the three act independently and multiply. Enough to get oceans, plains, plateaus, ranges, valleys
    info.offset = base + relief * pv + detail + jagged;
    info.height = std::clamp(int(std::floor(info.offset)), 1, CY - 2);

    return info;
}

int TerrainGen::SurfaceHeight(int wx, int wz) const
{
    return SampleColumn(wx, wz).height;
}

// Runs on a gen worker; chunk is private until staged, so unchecked writes are race-free
void TerrainGen::GenerateChunk(Chunk& chunk, glm::ivec2 coord) const
{
    // Heightmap with a 1-column border: slope at the chunk edge needs the neighbour chunk's heights.
    // Recomputed, not read from the neighbour, so chunks stay independent (no cross-chunk reads)
    constexpr int W = CX + 2, D = CZ + 2;
    const int baseX = coord.x * CX, baseZ = coord.y * CZ;

    // Noise can move the surface at most band = DENSITY_AMP / squash from offset (|n| <= 1 after Stretch).
    // Outside it the sign of density is known without sampling: that's what keeps calm columns cheap
    float offset[W][D], squash[W][D], band[W][D];
    float cont[CX][CZ], erosion[CX][CZ];            // surface rule needs them; border columns only need offset
    float minY = 1e9f, maxY = -1e9f;                // lowest band bottom / highest band top in this chunk

    for (int x = 0; x < W; ++x)
        for (int z = 0; z < D; ++z)
        {
            const ColumnInfo col = SampleColumn(baseX + x - 1, baseZ + z - 1);
            offset[x][z] = col.offset;
            squash[x][z] = col.squash;
            band[x][z] = DENSITY_AMP / col.squash;

            if (x >= 1 && x <= CX && z >= 1 && z <= CZ)
            {
                cont[x - 1][z - 1] = col.continentalness;
                erosion[x - 1][z - 1] = col.erosion;
            }

            minY = std::min(minY, offset[x][z] - band[x][z]);
            maxY = std::max(maxY, offset[x][z] + band[x][z]);
        }


    // Vertical range that needs noise, snapped outward to grid rows
    const int yLo = std::clamp(int(std::floor(minY)), 1, CY - 1);
    const int yHi = std::clamp(int(std::ceil(maxY)), 1, CY - 1);
    const int gy0 = yLo / CELL_Y;
    const int gy1 = yHi / CELL_Y + 1;     // always a node row above any queried y
    const int GY = gy1 - gy0 + 1;

    assert(yLo <= yHi && "band range empty: minY/maxY not updated?");

    // Grid nodes covering local x/z = -1 .. 16. floorDiv keeps negative world coords on the same
    // world-aligned lattice as positive ones (plain / rounds toward zero = seam at x = 0)
    auto floorDiv = [](int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); };
    const int gx0 = floorDiv(baseX - 1, CELL_XZ), gx1 = floorDiv(baseX + CX, CELL_XZ) + 1;
    const int gz0 = floorDiv(baseZ - 1, CELL_XZ), gz1 = floorDiv(baseZ + CZ, CELL_XZ) + 1;
    const int GX = gx1 - gx0 + 1, GZ = gz1 - gz0 + 1;

    // Heap, not stack: up to 7*7*33 floats; web pthread stacks are small
    std::vector<float> nodes(size_t(GX) * GY * GZ);
    auto node = [&](int ix, int iy, int iz) -> float& { return nodes[(size_t(ix) * GZ + iz) * GY + iy]; };

    for (int ix = 0; ix < GX; ++ix)
        for (int iz = 0; iz < GZ; ++iz)
            for (int iy = 0; iy < GY; ++iy)
            {
                const float wx = float((gx0 + ix) * CELL_XZ);
                const float wy = float((gy0 + iy) * CELL_Y);
                const float wz = float((gz0 + iz) * CELL_XZ);
                // Stretch to ~+-1 like the 2D fields (raw fBm sits in ~+-0.4); the clamp also guarantees |n| <= 1,
                // which BAND relies on (trilinear of values in [-1, 1] stays in [-1, 1])
                node(ix, iy, iz) = Stretch(m_densityNoise.Fbm(wx * DENSITY_FREQ, wy * DENSITY_Y_FREQ, wz * DENSITY_FREQ, DENSITY_OCT));
            }


    // Bias is exact per column (stage-2 detail and jagged crests survive); only the noise is interpolated
    auto isSolid = [&](int lx, int y, int lz) -> bool   // lx, lz in -1 .. 16
        {
            const float off = offset[lx + 1][lz + 1], b = band[lx + 1][lz + 1];
            if (y < off - b) return true;
            if (y > off + b) return false;

            const int wx = baseX + lx, wz = baseZ + lz;
            const int cx = floorDiv(wx, CELL_XZ), cz = floorDiv(wz, CELL_XZ), cy = y / CELL_Y;
            const float tx = float(wx - cx * CELL_XZ) / CELL_XZ;
            const float tz = float(wz - cz * CELL_XZ) / CELL_XZ;
            const float ty = float(y - cy * CELL_Y) / CELL_Y;
            const int ix = cx - gx0, iz = cz - gz0, iy = cy - gy0;

            auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
            const float n00 = lerp(node(ix, iy, iz), node(ix + 1, iy, iz), tx);
            const float n10 = lerp(node(ix, iy + 1, iz), node(ix + 1, iy + 1, iz), tx);
            const float n01 = lerp(node(ix, iy, iz + 1), node(ix + 1, iy, iz + 1), tx);
            const float n11 = lerp(node(ix, iy + 1, iz + 1), node(ix + 1, iy + 1, iz + 1), tx);
            const float n = lerp(lerp(n00, n10, ty), lerp(n01, n11, ty), tz);

            return (off - float(y)) * squash[lx + 1][lz + 1] + DENSITY_AMP * n > 0.0f;
        };


    // Topmost solid y per column, border included (for slope). Starts at the band top: above it is air
    int top[W][D];
    for (int x = 0; x < W; ++x)
        for (int z = 0; z < D; ++z)
        {
            int y = std::min(CY - 2, int(std::ceil(offset[x][z] + band[x][z])));
            while (y > 1 && !isSolid(x - 1, y, z - 1))
                --y;
            top[x][z] = y;
        }


    for (int x = 0; x < CX; ++x)
        for (int z = 0; z < CZ; ++z)
        {
            const int wx = baseX + x, wz = baseZ + z;
            const int height = top[x + 1][z + 1];
            const int slope = std::max({ std::abs(height - top[x][z + 1]), std::abs(height - top[x + 2][z + 1]),
                                          std::abs(height - top[x + 1][z]), std::abs(height - top[x + 1][z + 2]) });

            chunk.SetUnchecked(x, 0, z, BlockType::BEDROCK);

            // Pass 1 + 2 fused, top-down. `depth` = solid blocks since the last air above: 0 = exposed
            // to air (surface), 1..DIRT_DEPTH = subsurface, deeper = stone. Undersides of overhangs have
            // air BELOW, not above, so they stay stone. Lower surfaces (ground under an arch) get the
            // same rule with slope 0
            int depth = -1;               // -1 = nothing solid yet (column starts at its top block)
            BlockType subsurface = BlockType::STONE;
            for (int y = height; y >= 1; --y)
            {
                if (!isSolid(x, y, z))
                {
                    // Kniberg's water step: every air block below sea level is water. Also fills pockets under
                    // underwater overhangs, so physics doesn't flood them on load. Caves will need a smarter rule
                    if (y <= SEA_LEVEL)
                        chunk.SetUnchecked(x, y, z, BlockType::WATER);
                    depth = 0x7fff;       // re-arm: next solid below is a new exposed surface
                    continue;
                }

                if (depth < 0 || depth == 0x7fff)
                {
                    const BlockType surface = SurfaceBlock(y, (y == height) ? slope : 0, cont[x][z], erosion[x][z]);
                    subsurface = SubsurfaceBlock(surface);
                    chunk.SetUnchecked(x, y, z, surface);
                    depth = 1;
                }
                else
                {
                    chunk.SetUnchecked(x, y, z, depth <= DIRT_DEPTH ? subsurface : BlockType::STONE);
                    ++depth;
                }
            }

            // Air above the top but under sea level: open water over a deep column
            for (int y = height + 1; y <= SEA_LEVEL; ++y)
                chunk.SetUnchecked(x, y, z, BlockType::WATER);

            if (DEBUG_AXES && (wx == 0 || wz == 0) && height >= SEA_LEVEL)
                chunk.SetUnchecked(x, height + 1, z, BlockType::BRICK);
        }
}
