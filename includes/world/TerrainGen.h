// TerrainGen: deterministic world generation from the seed. Terrain shape, biomes, surface blocks,
// caves, ores, trees and plants, one chunk at a time.
#pragma once
#include <cstdint>
#include <initializer_list>
#include <vector>
#include <glm/glm.hpp>

class Chunk;

enum class BlockType : uint8_t;

/* One per world, owned by World. Immutable after construction: every member is const and every
 * method is const, so the gen workers call it concurrently with zero locking. Construction happens
 * in World's ctor, before StartChunkLoadWorkers, so thread start publishes it.
 **Never add mutable state (caches, counters) here: that needs per-thread storage or a lock. */
class TerrainGen
{
public:
    // Salts: one per noise layer so layers never share a field.
    enum class Salt : uint32_t
    {
        Height       = 1,
        Continental  = 2,
        Erosion      = 3,
        PeaksValleys = 4,
        Jagged       = 5,
        Density      = 6,
        Grass        = 7,
        Flower       = 8,
        PlantDice    = 9,
        Forest       = 10,
        Tree         = 11,
        Cheese       = 12,
        Spaghetti1   = 13,
        Spaghetti2   = 14,
        Entrance1    = 15,      // were Noodle1/2: same fields, new job (worlds change anyway: delete saves/)
        Entrance2    = 16,
        Gravel       = 17,      // ores and gravel: one salt per kind
        Coal         = 18,
        Iron         = 19,
        Gold         = 20,
        Diamond      = 21,
        BlobEdge     = 22,      // per-block dice for the ragged blob edge
        Temperature  = 23,      // biomes: two slow climate fields
        Humidity     = 24,
        BiomeJitter  = 25       // per-column nudge to both: ragged biome borders
    };

    // What grows and what the ground is made of, the terrain shape never depends on it.
    enum class Biome : uint8_t { Plains, Forest, BirchForest, Taiga, Tundra, Desert };

    struct Climate
    {
        float temperature;
        float humidity;
        Biome biome;
    };

    // Everything that decided one column's height; for the debug overlay.
    struct ColumnInfo
    {
        float continentalness;
        float erosion;
        float peaksValleys;
        float offset;       // where density polynomial crosses zero
        float squash;       // 3D density squash: low = high overhangs, high= calmer
        int   height;
    };

    explicit TerrainGen(uint32_t seed);
    TerrainGen(const TerrainGen&) = delete;
    TerrainGen& operator=(const TerrainGen&) = delete;

    void GenerateChunk(Chunk& chunk, glm::ivec2 chunkCoord) const;

    [[nodiscard]] ColumnInfo SampleColumn(int wx, int wz) const;
    [[nodiscard]] BlockType  GroundCover(int wx, int wz, Biome biome) const;    // selects a flower, grass, fern or AIR for a world-space column
    [[nodiscard]] Climate    ClimateAt(int wx, int wz) const;           // temperature, humidity, biome of a column
    [[nodiscard]] static const char* BiomeName(Biome biome) noexcept;
    [[nodiscard]] uint32_t   Seed() const noexcept { return m_seed; }

private:
    // 2D Perlin field decorrelated per (seed, salt); see TerrainGen.cpp.
    struct Noise2D
    {
        float ox, oy, oz;

        Noise2D(uint32_t seed, TerrainGen::Salt salt);
        [[nodiscard]] float Sample(float x, float z) const;
        [[nodiscard]] float Fbm(float x, float z, int octaves, float lacunarity, float gain) const;
        [[nodiscard]] float RidgedFbm(float x, float z, int octaves) const;
    };

    struct Noise3D
    {
        float ox, oy, oz;

        Noise3D(uint32_t seed, TerrainGen::Salt salt);
        [[nodiscard]] float Fbm(float x, float y, float z, int octaves) const;
    };

    const uint32_t m_seed;

    const Noise2D m_continentalNoise;
    const Noise2D m_erosionNoise;
    const Noise2D m_peaksValleysNoise;
    const Noise2D m_detailNoise;
    const Noise2D m_jaggedNoise;
    const Noise2D m_grassNoise;
    const Noise2D m_flowerNoise;
    const Noise2D m_forestNoise;
    const Noise2D m_temperatureNoise;
    const Noise2D m_humidityNoise;
    const Noise3D m_densityNoise;
    const Noise3D m_cheeseNoise;        // caverns: carve where low
    const Noise3D m_spaghettiNoise1;    // tunnels: carve where both are near zero
    const Noise3D m_spaghettiNoise2;
    const Noise3D m_entranceNoise1;     // entrance tunnels: same idea, steep, only near the surface
    const Noise3D m_entranceNoise2;

    // Piecewise monotone cubic through the points (x ascending) to define various noise values.
    class Spline
    {
    public:
        Spline(std::initializer_list<glm::vec2> points);
        [[nodiscard]] float Eval(float x) const;

    private:
        std::vector<glm::vec2> m_points;
        std::vector<float>     m_tangents;  // precomputed once; Eval is read-only
    };

    const Spline m_baseHeight;      // continentalness -> height (oceans, coast, inland)
    const Spline m_inland;          // continentalness -> 0..1, how much relief is allowed (0 at sea)
    const Spline m_relief;          // erosion -> relief amplitude in blocks (low erosion = mountains)
    const Spline m_peaksValleys;    // PV -> -1..1 multiplier on relief (valley floor .. summit)
    const Spline m_squash;          // erosion -> density squashed (blended to calm toward the sea)
    const Spline m_grassChance;     // grass noise -> chance that a grass block grows a grass plant
    const Spline m_treeChance;      // forest vs open land
};
