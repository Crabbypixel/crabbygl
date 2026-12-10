// Thread names: see the header comment in World.h.
#include "world/BlockType.h"
#include "world/Chunk.h"
#include "world/Raycast.h"
#include "world/World.h"
#include "world/BlockRegistry.h"
#include "world/LightingSystem.h"

World::World() : m_worldPhysics(this), m_lightingSystem(this), m_terrainGen(1337)
{
    m_chunks.reserve(1000);
    m_storageHandler.Start();
}

World::~World()
{
	// If exception path or early exit, call StopAllWorkers to ensure clean shutdown.
    if (!m_loader.StopRequested())
        StopAllWorkers();
}

// ----- Coord helpers ------------------------------------------------
// Get chunk coord from world coords.
glm::ivec2 World::ChunkCoord(float worldX, float worldZ)
{
    return {
        (int)std::floor(worldX / (float)CX),
        (int)std::floor(worldZ / (float)CZ)
    };
}

// Get local chunk coord from world coords.
glm::ivec3 World::ChunkLocalCoord(int worldX, int worldY, int worldZ)
{
    // & (CX - 1) == floor-mod for a power of two, negatives included (-1 -> 15).
    return {
        worldX & (CX - 1),
        worldY,
        worldZ & (CZ - 1)
    };
}

// ----- Chunk access ------------------------------------------------
Chunk* World::GetChunk(int worldX, int worldZ)
{
    auto it = m_chunks.find(ChunkOf(worldX, worldZ));
    return (it != m_chunks.end()) ? it->second.get() : nullptr;
}

const Chunk* World::GetChunk(int worldX, int worldZ) const
{
    auto it = m_chunks.find(ChunkOf(worldX, worldZ));
    return (it != m_chunks.end()) ? it->second.get() : nullptr;
}

// ----- Block access ------------------------------------------------
bool World::IsSolid(int worldX, int worldY, int worldZ) const
{
    return ::IsSolid(GetBlock(worldX, worldY, worldZ));
}

BlockType World::GetBlock(int worldX, int worldY, int worldZ) const
{
    if (worldY < 0 || worldY >= CY)
        return BlockType::AIR;

    const Chunk* chunk = GetChunk(worldX, worldZ);
    if (!chunk)
        return BlockType::AIR;

    auto l = ChunkLocalCoord(worldX, worldY, worldZ);
    return chunk->Get(l.x, l.y, l.z);               // locks before accessing
}

void World::SetBlock(int worldX, int worldY, int worldZ, BlockType type)
{
    if (worldY < 0 || worldY >= CY)
        return;

    Chunk* chunk = GetChunk(worldX, worldZ);
    if (!chunk)
        return;

    auto l = ChunkLocalCoord(worldX, worldY, worldZ);
    const BlockType old = chunk->Set(l.x, l.y, l.z, type);

    // Every block write (player, falling sand, water) goes through here, so lighting is told here.
    // Light only depends on opacity and emission: a change that keeps both (air <-> water, flower -> air)
    // needs no BFS. Called after Set() returned, so the chunk lock is already released.
    const bool lightChanged = IsOpaque(old) != IsOpaque(type) || GetDef(old).lightEmission != GetDef(type).lightEmission;

    if (lightChanged)
    {
        if (IsOpaque(type) || GetDef(type).lightEmission > 0)
            m_lightingSystem.NotifyBlockPlaced(worldX, worldY, worldZ, type);
        else
            m_lightingSystem.NotifyBlockRemoved(worldX, worldY, worldZ);
    }

    MarkAdjacentChunksDirty(worldX, worldY, worldZ);
}

// ----- File IO ------------------------------------------------
void World::AutosaveTick()
{
    m_storageHandler.AutosaveTick(m_chunks);
}

void World::UnloadChunks()
{
    // Save modified chunks
    m_storageHandler.SaveAllNow(m_chunks);

    // Unload chunks from memory
    m_chunkRenderer.Clear();
    m_chunks.clear();
}

// ----- Block edits ------------------------------------------------
bool World::PlaceBlock(const RaycastHit& hit, BlockType type)
{
    // Empty hand places nothing. Raycast skips water, so the target can be a water
    // cell that SetBlock(AIR) would erase.
    if (type == BlockType::AIR || !hit.hit)
        return false;

    BlockType hitBlockType = GetBlock(hit.blockPos.x, hit.blockPos.y, hit.blockPos.z);

	// Prevent placing beside non-solid blocks (cross-face blocks like grass, flowers, etc.).
    if (IsCross(hitBlockType))
        return false;

    glm::ivec3 target = hit.blockPos + hit.normal;

    // Prevent placing inside solid blocks
    if (IsSolid(target.x, target.y, target.z))
        return false;

    auto orientLog = [&](BlockType x, BlockType y, BlockType z) -> bool {
        if (type != x && type != y && type != z)
            return false;

		type = (hit.normal.x != 0) ? x : (hit.normal.z != 0) ? z : y;
        return true;
    };

    // Log blocks have directional variants based on placement face.
    orientLog(BlockType::OAK_LOG_X, BlockType::OAK_LOG_Y, BlockType::OAK_LOG_Z) ||
        orientLog(BlockType::BIRCH_LOG_X, BlockType::BIRCH_LOG_Y, BlockType::BIRCH_LOG_Z) ||
        orientLog(BlockType::SPRUCE_LOG_X, BlockType::SPRUCE_LOG_Y, BlockType::SPRUCE_LOG_Z);

    SetBlock(target.x, target.y, target.z, type);

    return true;
}

bool World::BreakBlock(const RaycastHit& hit)
{
    if (!hit.hit)
        return false;

    SetBlock(hit.blockPos.x, hit.blockPos.y, hit.blockPos.z, BlockType::AIR);

    return true;
}

void World::MarkAdjacentChunksDirty(int wx, int wy, int wz)
{
	glm::ivec3 local = ChunkLocalCoord(wx, wy, wz);

    const bool minX = (local.x == 0);
	const bool maxX = (local.x == CX - 1);

	const bool minZ = (local.z == 0);
	const bool maxZ = (local.z == CZ - 1);

	auto markDirty = [&](int dx, int dz) {
        if (Chunk* c = GetChunk(wx + dx, wz + dz))
            c->dirty = true;
	};

	// Cross neighbors
	if (minX) markDirty(-1, 0);
	if (maxX) markDirty(1, 0);

	if (minZ) markDirty(0, -1);
	if (maxZ) markDirty(0, 1);

	// Diagonal neighbors
	if (minX && minZ) markDirty(-1, -1);
	if (minX && maxZ) markDirty(-1, 1);

	if (maxX && minZ) markDirty(1, -1);
	if (maxX && maxZ) markDirty(1, 1);
}

// ----- Textures ------------------------------------------------
void World::SetChunkShader(Shader& shader)
{
    m_chunkRenderer.SetChunkShader(shader);
}

void World::LoadAtlasTexture(const char* path)
{
    m_chunkRenderer.LoadAtlasTexture(path);
}

// ----- Infinite World ------------------------------------------------
void World::UpdateChunkStreaming(const glm::vec3& playerPos)
{
    m_playerPos = playerPos;
    glm::ivec2 playerChunkCoord = ChunkCoord(playerPos.x, playerPos.z);
    m_playerChunk = playerChunkCoord;

    auto distSq = [&playerChunkCoord](glm::ivec2 c)
    {
        const glm::ivec2 d = c - playerChunkCoord;
        return d.x * d.x + d.y * d.y;
    };

	// Optimization: If the player is still in the same chunk as last update, and all chunks in the view distance are
    // already loaded (or queued for loading), then skip the entire function to avoid unnecessary load/unload operations.
    if (playerChunkCoord == m_lastPlayerChunk)
    {
        bool hasAllChunksLoaded = true;

        for (int dx = -m_viewDist; dx <= m_viewDist && hasAllChunksLoaded; ++dx)
        {
            for (int dz = -m_viewDist; dz <= m_viewDist && hasAllChunksLoaded; ++dz)
            {
                if (dx * dx + dz * dz > m_viewDist * m_viewDist)
                    continue;

                glm::ivec2 c = { playerChunkCoord.x + dx, playerChunkCoord.y + dz };

                // If this chunk is in neither the map nor the load queue, it is not loaded.
                // Else, proceed with load/unload below.
                if (!m_chunks.contains(c) && !m_loader.IsReserved(c))
                    hasAllChunksLoaded = false;
            }
        }

		// If the player is still in the same chunk and all chunks in the view distance are loaded
        // (or yet to be loaded in the queue), then no need to load/unload anything, directly skip the entire function.
        // ** A chunk whose unload was deferred last pass must be retried even though the player has not moved.
        if (hasAllChunksLoaded && !m_unloadDeferred)
            return;
    }
    else
    {
        m_lastPlayerChunk = playerChunkCoord;
    }

    // ----- Unload ------------------------------------------------
    // Make list of chunks to unload.
    std::vector<glm::ivec2> chunksToUnload;
    for (auto& [chunkCoord, _] : m_chunks)
    {
        glm::ivec2 d = chunkCoord - playerChunkCoord;

		// If chunk is outside the unload distance, mark for unload.
        if (d.x * d.x + d.y * d.y > m_unloadDist * m_unloadDist)
            chunksToUnload.push_back(chunkCoord);
    }

    // Actually unload
    m_unloadDeferred = false;
    for (auto& chunkCoord : chunksToUnload)
    {
        // Guard check: Defer unloading if the chunk is being meshed.
        if (m_meshScheduler.IsPinned(chunkCoord))
        {
            m_unloadDeferred = true;    // retry next frame, even if the player stays in this chunk
            continue;                   // deferred, retry unloading this chunk next time when worker is done
        }

        // Now unload from memory but first save modified chunks to disk.
        auto it = m_chunks.find(chunkCoord);

        // Snapshot now; the chunk itself is destroyed below on this thread as usual.
        if (it != m_chunks.end() && it->second->unsaved)
            m_storageHandler.QueueSave(*it->second);

        // Remove chunk from memory
        m_chunkRenderer.RemoveChunk(chunkCoord);
        m_chunks.erase(chunkCoord);
    }

    // ----- Load ------------------------------------------------
    // Snapshot in-flight saves so the view loop runs unlocked:
    // the save worker takes this mutex after every write and would block on us mid-loop.
    // A stale snapshot is safe, a save finishing mid-loop only delays that load one pass,
    // and none can start, since only the renderer thread queues saves.
    const std::unordered_map<glm::ivec2, int, IVec2Hash> savesInFlight = m_storageHandler.SavesInFlight();

    // Make list of chunks to load.
    std::vector<glm::ivec2> chunksToLoad;
    {
        for (int dx = -m_viewDist; dx <= m_viewDist; ++dx)
        {
            for (int dz = -m_viewDist; dz <= m_viewDist; ++dz)
            {
                // If chunk is outside the view distance, skip.
                if (dx * dx + dz * dz > m_viewDist * m_viewDist)
                    continue;

                // Candidate chunk coord to load
                glm::ivec2 chunkCoord = { playerChunkCoord.x + dx, playerChunkCoord.y + dz };

                // If chunk coord isn't present, push to load list.
                // But if the coord is present in save in-flight list - if coord
                // is queued for saving or in process of saving to disk, then defer.
                if (!m_chunks.contains(chunkCoord) && !savesInFlight.contains(chunkCoord))
                    chunksToLoad.push_back(chunkCoord);
            }
        }
    }

	// Sort based on the distance to player - closer chunks get loaded first for better player experience.
    std::sort(chunksToLoad.begin(), chunksToLoad.end(), [&](glm::ivec2 a, glm::ivec2 b) { return distSq(a) < distSq(b); });

    // Actually load
    m_loader.Request(chunksToLoad, playerChunkCoord, m_viewDist);
}

void World::CommitGeneratedChunks()
{
    // Move the chunks from the staging region (done by loading workers)
    // to local main thread memory - directly accessing staging region leads to data races.
    ChunkMap queued;
    m_loader.TakeFinished(queued);

    // Actually move to the core chunk data.
    // Mark the chunks dirty for meshing.
    for (auto& [coord, chunkPtr] : queued)
    {
        chunkPtr->modified = false;
        chunkPtr->unsaved = false;
        chunkPtr->dirty = true;

        m_chunks[coord] = std::move(chunkPtr);
        m_chunkRenderer.AddChunk(coord);

        // Seed this chunk's light from its 4 axial neighbors.
        // Neighbors must NOT be re-initialized
        m_lightingSystem.InitChunkLight(m_chunks.find(coord)->second.get());

        m_worldPhysics.OnChunkLoaded(*m_chunks.find(coord)->second);

        // Dirty all 8 neighbors now that this chunk is in the live map: they may have been
        // meshed with a null pointer for it, so they rebuild with real neighbor data.

        for (auto& off : NEIGHBOR_OFFSETS)
        {
            auto neighboringChunk = m_chunks.find(coord + off);

            if (neighboringChunk != m_chunks.end())
                neighboringChunk->second->dirty = true;
        }

        /*
         * Release the chunk from chunk reservations only AFTER loading and staging is complete.
         *
         * m_chunkLoadReservations prevents the main thread from re-scheduling
         * a coord that is already in-flight (queued or sitting in staging).
         *
         * If the worker erased the reservation inside the thread itself, a race opens:
         *   Worker  -> pushes to staging, erases reservation
         *   Main    -> sees coord absent from chunks AND reservations
		 *           -> re-schedules same coord -> double generation -> mesh workers holding
         *              raw chunk ptrs now point at freed memory (UAF) -> lost edits, UB, etc.
         *
         * Safe ordering:
         *   Worker  -> generate -> push to staging  (reservation held)
         *   Main    -> promote staging -> insert into chunks
         *           -> THEN erase reservation here  <- earliest safe point
         */
        m_loader.Release(coord);
    }

    // Drain border seeds NOW so SyncRenderer meshes fully lit chunks (no dark first mesh, no double mesh),
    // and so the lighting queues never carry Chunk* across next frame's unload.
    if (!queued.empty())
        m_lightingSystem.Update();
}

void World::SyncRenderer()
{
    // Phase 1: Enqueue dirty chunks to mesh workers.
    m_meshScheduler.Schedule(m_chunks, m_playerChunk);

    // Phase 2: Drain mesh staging, move the meshes from staging region to local main thread memory.
    MeshUploads meshUploads, waterMeshUploads;
    m_meshScheduler.Drain(m_playerChunk, meshUploads, waterMeshUploads);

    // Phase 3: Upload meshes to the GPU.
    m_chunkRenderer.Upload(meshUploads, waterMeshUploads);
}

void World::DrawAll(const glm::mat4& proj, const glm::mat4& view)
{
    m_chunkRenderer.Draw(proj, view);
}

// ----- Multithreading ------------------------------------------------
// Start and Stop workers.
void World::StartChunkLoadWorkers(int count)
{
    m_loader.Start(count);
}

void World::StartMeshWorkers(int count)
{
    m_meshScheduler.Start(count);
}

void World::StopAllWorkers()
{
    // Initiate shutdown
    m_loader.RequestStop();             // sets its flag under the load job mutex and wakes the load workers
    m_storageHandler.RequestStop();     // like m_meshScheduler below; the save worker still drains its queue
    m_meshScheduler.RequestStop();      // sets its own flag under its own job mutex and wakes its workers

    // Join the save worker
    m_storageHandler.Join();

    // Join mesh workers
    m_meshScheduler.Join();

    // Join chunk load workers
    m_loader.Join();
}

void World::SetViewDistance(int chunks)
{
    m_viewDist = std::clamp(chunks, MIN_VIEW_DIST, MAX_VIEW_DIST);
    m_unloadDist = m_viewDist + UNLOAD_GAP;

    // UpdateChunkStreaming skips its full pass while the player stays in one chunk and everything
    // in view is loaded, which is exactly the case after shrinking: force one pass to unload
    // as if the player had just crossed a border.
    m_lastPlayerChunk = { INT_MAX, INT_MAX };
}

World::MemoryStats World::GetMemoryStats() const
{
    MemoryStats m;
    m.chunks = m_chunks.size();
    m.chunkBytes = m_chunks.size() * sizeof(Chunk);

    // GPU vertex buffers
    m.meshBytes = m_chunkRenderer.MeshBytes();

    return m;
}

World::QueueDepths World::GetQueueDepths()
{
    QueueDepths d;
    d.load = m_loader.QueuedJobs();
    d.mesh = m_meshScheduler.QueuedJobs();
    d.meshStaged = m_meshScheduler.StagedMeshes();
    d.save = m_storageHandler.PendingSaves();

    return d;
}