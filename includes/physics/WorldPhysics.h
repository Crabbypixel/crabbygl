// WorldPhysics: fixed-step block physics at 20 ticks per second. Gravity blocks (sand, gravel) and
// flowing water, driven by dirty sets so only changed cells are re-evaluated. Renderer thread only.
#pragma once
#include <glm/glm.hpp>

#include <unordered_map>
#include <unordered_set>

class World;
class Chunk;
enum class BlockType : uint8_t;

class WorldPhysics
{
public:
    WorldPhysics(World* world) : m_world(world) {}

	// No copying or moving - physics state is tightly coupled to the world and shouldn't be duplicated.
	WorldPhysics(const WorldPhysics&) = delete;
	WorldPhysics(WorldPhysics&&) = delete;
    WorldPhysics& operator=(const WorldPhysics&) = delete;
	WorldPhysics& operator=(WorldPhysics&&) = delete;

    static constexpr float TICK_RATE = 20.0f;          // 20 ticks per second
	static constexpr float TICK_DT = 1.0f / TICK_RATE;
    static constexpr int MAX_FLOW_DIST = 7;            // flowing water reaches 7 cells from a source/falling water
    static constexpr int WATER_TICK_INTERVAL = 5;      // update water every Nth physics tick
    static constexpr int DROP_SEARCH_RADIUS = 4;       // how far flowing water looks for a hole to drain
    static constexpr bool INFINITE_SOURCES = true;     // 2 horizontal sources over a floor make a third

	// Call every frame with real delta time, but physics will only update at fixed intervals (TICK_DT).
	int Update(float dt);

	// Call when any block is placed or broken by the player.
	void NotifyBlockChanged(int wx, int wy, int wz);

    void OnChunkLoaded(const Chunk& chunk);

private:
    World* m_world = nullptr;
	float m_accumulator = 0.0f;		// accumulated time since last physics update

    // Boost-combine hash for glm::ivec3.
    // Simple XOR hashes cluster badly — positions on the same axis collide.
    struct IVec3Hash
    {
        size_t operator()(const glm::ivec3& v) const noexcept
        {
            size_t h = 0;
            auto combine = [&](int n)
            {
                // Spreads bits across the full size_t range.
                // Breaks the symmetry that XOR lacks.
                h ^= std::hash<int>()(n) + 0x9e3779b9u + (h << 6) + (h >> 2);
            };

            combine(v.x);
            combine(v.y);
            combine(v.z);

            return h;
        }
    };

    using DirtySet = std::unordered_set<glm::ivec3, IVec3Hash>;

	DirtySet m_dirtyBlocks;		// set of block positions that changed since last physics update
	DirtySet m_nextDirtyBlocks;	// set of block positions that will be dirty in the next physics update

	// Runs one tick of physics updates, processing all blocks in m_dirtyBlocks and 
    // updating m_nextDirtyBlocks with any blocks that need to be re-evaluated on the next tick.
    void Tick();

    // Water:
    int m_tickCount = 0;        // counts ticks
    DirtySet m_waterDirty;      // water cells evaluated this water step
    DirtySet m_nextWaterDirty;  // water cells that will be dirty in the next physics update

    // Final writes after one water step, after each cell has been evaluated for that physics update.
    std::unordered_map<glm::ivec3, BlockType, IVec3Hash> m_waterWrites;
    
    // Runs one tick of water updates; similar to sand/gravel physics.
    void TickWater();

    [[nodiscard]] bool SpreadSideways(const glm::ivec3& p, BlockType type) const; // returns if water can flow sideways
    [[nodiscard]] BlockType Read(const glm::ivec3& p) const;                      // returns air or bedrock depending on the block present at p, if not spreadable return bedrock else air
    void ComputeOutflow(const glm::ivec3& p, BlockType state);                    // compute water flow
    void ProposeWrite(const glm::ivec3& p, BlockType type);                       // propose a write, checks and resolves if two or more flows clash
    void DirtyWaterAround(const glm::ivec3& p);                                   // dirty water around for water physics
    [[nodiscard]] BlockType ComputeWaterState(const glm::ivec3& p) const;
    void FindFlowDirections(const glm::ivec3& p, bool outDirs[4]) const;

	// Returns true if the block type is affected by gravity (e.g. sand, gravel).
	[[nodiscard]] static bool IsGravityBlock(BlockType type) noexcept;
};