// Thread names: see the header comment in World.h
#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"

#define STB_PERLIN_IMPLEMENTATION
#include "stb/stb_perlin.h"

#include "rendering/ChunkMesh.h"
#include "world/BlockType.h"
#include "world/Chunk.h"
#include "world/Raycast.h"
#include "world/World.h"
#include "world/BlockRegistry.h"
#include "world/ChunkMeshBuilder.h"
#include "world/LightingSystem.h"
#include "world/ChunkCodec.h"
#include "rendering/Shader.h"
#include "debug/Log.h"

#include <stdexcept>

static constexpr glm::ivec2 GUARDED_NEIGHBORS[] =
{
    { 1,  0 },
    {-1,  0 },
    { 0,  1 },
    { 0, -1 },

    { 1,  1 },
    { 1, -1 },
    {-1,  1 },
    {-1, -1 }
};

World::World() : m_worldPhysics(this), m_lightingSystem(this), m_terrainGen(1337)
{
    chunks.reserve(1000);
    m_chunkSaveWorker = std::thread(&World::SaveWorkerLoop, this);
}

World::~World()
{
	// If exception path or early exit, call StopAllWorkers to ensure clean shutdown
    if (!m_shutdown)
        StopAllWorkers();
}

// ----- Coord helpers ------------------------------------------------
// Get chunk coord from world coords
glm::ivec2 World::ChunkCoord(float worldX, float worldZ)
{
    return {
        (int)std::floor(worldX / (float)CX),
        (int)std::floor(worldZ / (float)CZ)
    };
}

// Get local chunk coord from world coords
glm::ivec3 World::ChunkLocalCoord(int worldX, int worldY, int worldZ)
{
    return {
        (worldX % CX + CX) % CX,
        worldY,
        (worldZ % CZ + CZ) % CZ
    };
}

// ----- Chunk access ------------------------------------------------
Chunk* World::GetChunk(int worldX, int worldZ)
{
    auto it = chunks.find(ChunkCoord(worldX, worldZ));
    return (it != chunks.end()) ? it->second.get() : nullptr;
}

const Chunk* World::GetChunk(int worldX, int worldZ) const
{
    auto it = chunks.find(ChunkCoord(worldX, worldZ));
    return (it != chunks.end()) ? it->second.get() : nullptr;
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
    return chunk->Get(l.x, l.y, l.z);               // Locks before accessing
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
    // needs no BFS. Called after Set() returned, so the chunk lock is already released
    const bool lightChanged = IsOpaque(old) != IsOpaque(type) || GetDef(old).lightEmission != GetDef(type).lightEmission;

    if (lightChanged)
    {
        if (IsOpaque(type) || GetDef(type).lightEmission > 0)
            m_lightingSystem.NotifyBlockPlaced(worldX, worldY, worldZ, type);
        else
            m_lightingSystem.NotifyBlockRemoved(worldX, worldY, worldZ);
    }

    // TODO: Mark this & neighboring chunks dirty - this is the reason for seam issue in world physics, to be done later
    // NOTE: This still has a visual bug
    MarkAdjacentChunksDirty(worldX, worldY, worldZ);
}

// ----- World generation ------------------------------------------------
// Invoked by worker
bool World::FillChunk(Chunk& chunk, glm::ivec2 coord)
{
    // Biome per column for the mesher's grass tint. Pure function of (seed, x, z): same for generated and loaded chunks
    for (int x = 0; x < CX; ++x)
        for (int z = 0; z < CZ; ++z)
            chunk.biome[x][z] = static_cast<uint8_t>(m_terrainGen.ClimateAt(coord.x * CX + x, coord.y * CZ + z).biome);

    // Try loading from disk first
    if (LoadChunkFromDisk(chunk, coord))
        return true;

    m_terrainGen.GenerateChunk(chunk, coord);
    return false;
}

// ----- File IO ------------------------------------------------
bool World::WriteBlocks(glm::ivec2 coord, const BlockArray& blocks)
{
    std::vector<uint8_t> blob = ChunkCodec::Encode(blocks);

    // Logs its own errors. On failure the previous version on disk is still intact (copy-on-write).
    return m_regions.Write(coord, blob);
}

void World::QueueSave(Chunk& chunk)
{
    // Snapshot on the render thread: the only writer of committed chunks, so the copy is the
    // chunk exactly as of this frame. Shared lock: mesh workers reading it are not blocked
    SaveJob job{ chunk.chunkPos, std::make_unique<BlockArray>() };
    chunk.CopyBlocks(*job.blocks);

    // Cleared here, not when the write lands: an edit after this point must queue a NEW snapshot
    chunk.unsaved = false;

    {
        std::lock_guard<std::mutex> lock(m_chunkSaveMutex);
        ++m_savesInFlight[chunk.chunkPos];
        m_chunkSaveQueue.push(std::move(job));
    }
    m_chunkSaveCV.notify_one();
}

void World::AutosaveTick()
{
    const auto now = std::chrono::steady_clock::now();
    if (now - m_lastAutosave < AUTOSAVE_INTERVAL)
        return;

    m_lastAutosave = now;

    // Only chunks edited since their last snapshot: a few per minute of play, each ~5 us to copy
    for (auto& [_, chunk] : chunks)
        if (chunk->unsaved)
            QueueSave(*chunk);
}

bool World::LoadChunkFromDisk(Chunk& chunk, glm::ivec2 coord)
{
    std::vector<uint8_t> blob;
    if (!m_regions.Read(coord, blob))
        return false;                   // never saved: the caller generates it

    // DecodeBlocks leaves the chunk untouched on failure, so the caller's GenerateChunk starts from clean air
    if (!chunk.DecodeBlocks(blob.data(), blob.size()))
    {
        Log::Warn("Saved chunk {},{} failed CRC/validation, regenerating", coord.x, coord.y);
        return false;
    }

    return true;
}

void World::UnloadChunks()
{
    // Save modified chunks
    for (auto& [_, chunk] : chunks)
    {
        if (chunk->unsaved)
        {
            // Workers are already joined (Main calls StopAllWorkers first), so write directly.
            // Heap snapshot: 64 KiB on the stack is the Emscripten pthread-stack limit
            auto snapshot = std::make_unique<BlockArray>();
            chunk->CopyBlocks(*snapshot);
            WriteBlocks(chunk->chunkPos, *snapshot);
            chunk->unsaved = false;
        }
    }

    // Unload chunks from memory
    for (auto& [coord, chunk] : chunks)
    {
        if (m_chunkMeshes.contains(coord))
        {
            m_chunkMeshes[coord].Destroy();
            m_chunkMeshes.erase(coord);
        }

        if (m_waterMeshes.contains(coord))
        {
            m_waterMeshes[coord].Destroy();
            m_waterMeshes.erase(coord);
        }
    }

    chunks.clear();
    m_chunkMeshes.clear();
    m_waterMeshes.clear();
}

// ----- Raycast CRUD ------------------------------------------------
bool World::PlaceBlock(const RaycastHit& hit, BlockType type)
{
    if (!hit.hit)
        return false;

    BlockType hitBlockType = GetBlock(hit.blockPos.x, hit.blockPos.y, hit.blockPos.z);

	// Prevent placing beside non-solid blocks (cross-face blocks like grass, flowers, etc.)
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

    // Log blocks have directional variants based on placement face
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
    m_chunkShader = &shader;

    shader.use();
    shader.setInt("u_atlas", 1);   // single sampler, slot 1
}

void World::LoadAtlasTexture(const char* path)
{
    int w, h, channels;
    unsigned char* data = stbi_load(path, &w, &h, &channels, 0);
    
    // Without the block atlas every chunk renders black: making the game unplayable
    if (!data)
        throw std::runtime_error(std::format("Block atlas load failed: {}", path));

    unsigned int id;
    glGenTextures(1, &id);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, id);

    GLenum fmt = (channels == 4) ? GL_RGBA : GL_RGB;
    glTexImage2D(GL_TEXTURE_2D, 0, fmt, w, h, 0, fmt, GL_UNSIGNED_BYTE, data);
    glGenerateMipmap(GL_TEXTURE_2D);

    // Nearest-neighbor keeps pixel art crisp
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 2);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    stbi_image_free(data);

    m_atlasTexture = id;
}

// ----- Frustum Culling ------------------------------------------------
// Calculate planes
void Frustum::Extract(const glm::mat4& vp)
{
    planes[0] = glm::vec4(vp[0][3] + vp[0][0], vp[1][3] + vp[1][0], vp[2][3] + vp[2][0], vp[3][3] + vp[3][0]); // left
    planes[1] = glm::vec4(vp[0][3] - vp[0][0], vp[1][3] - vp[1][0], vp[2][3] - vp[2][0], vp[3][3] - vp[3][0]); // right
    planes[2] = glm::vec4(vp[0][3] + vp[0][1], vp[1][3] + vp[1][1], vp[2][3] + vp[2][1], vp[3][3] + vp[3][1]); // bottom
    planes[3] = glm::vec4(vp[0][3] - vp[0][1], vp[1][3] - vp[1][1], vp[2][3] - vp[2][1], vp[3][3] - vp[3][1]); // top
    planes[4] = glm::vec4(vp[0][3] + vp[0][2], vp[1][3] + vp[1][2], vp[2][3] + vp[2][2], vp[3][3] + vp[3][2]); // near
    planes[5] = glm::vec4(vp[0][3] - vp[0][2], vp[1][3] - vp[1][2], vp[2][3] - vp[2][2], vp[3][3] - vp[3][2]); // far

    for (auto& p : planes)
        p /= glm::length(glm::vec3(p));
}

bool Frustum::ContainsAABB(const glm::vec3& minP, const glm::vec3& maxP) const
{
    for (const auto& plane : planes)
    {
        glm::vec3 pv = {
            plane.x >= 0 ? maxP.x : minP.x,
            plane.y >= 0 ? maxP.y : minP.y,
            plane.z >= 0 ? maxP.z : minP.z
        };

        if (glm::dot(glm::vec3(plane), pv) + plane.w < 0.0f)
            return false;
    }

    return true;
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
    // already loaded (or queued for loading), then skip the entire function to avoid unnecessary load/unload operations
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

                // If player chunk is NOT found in both core chunk data OR queued data for loading -> not loaded
                // Else, proceed with load/unload below
                if (!chunks.count(c) && !m_chunkLoadReservations.count(c))
                    hasAllChunksLoaded = false;
            }
        }

		// If the player is still in the same chunk and all chunks in the view distance are loaded
        // (or yet to be loaded in the queue), then no need to load/unload anything, directly skip the entire function
        if (hasAllChunksLoaded)
            return;
    }
    else
    {
        m_lastPlayerChunk = playerChunkCoord;
    }

    // ----- Unload ------------------------------------------------
    // Make list of chunks to unload
    std::vector<glm::ivec2> chunksToUnload;
    for (auto& [chunkCoord, _] : chunks)
    {
        glm::ivec2 d = chunkCoord - playerChunkCoord;
        
		// If chunk is outside the unload distance, mark for unload
        if (d.x * d.x + d.y * d.y > m_unloadDist * m_unloadDist)
            chunksToUnload.push_back(chunkCoord);
    }

    // Actually unload
    for (auto& chunkCoord : chunksToUnload)
    {
        // Guard check: Defer unloading if the chunk is being meshed
        {
            std::lock_guard<std::mutex> lock(m_chunkMeshUsageGuardMutex);
            if (m_chunkMeshUsageGuards.count(chunkCoord))
                continue;               // Deferred, retry unloading this chunk next time when worker is done
        }

        // Now unload from memory but first save modified chunks to disk
        auto it = chunks.find(chunkCoord);

        // Snapshot now; the chunk itself is destroyed below on this thread as usual
        if (it != chunks.end() && it->second->unsaved)
            QueueSave(*it->second);

        // Remove chunk from memory
        // erase alone: ~ChunkMesh calls Destroy(), and operator[] would first create a mesh that isn't there
        m_chunkMeshes.erase(chunkCoord);

        m_waterMeshes.erase(chunkCoord);

        chunks.erase(chunkCoord);
    }

    // ----- Load ------------------------------------------------
    // Snapshot in-flight saves (a handful) so the ~800-iteration view loop runs unlocked:
    // the save worker takes this mutex after every write and would block on us mid-loop.
    // Stale snapshot is safe: a save finishing mid-loop only delays that load one pass,
    // and none can start, since only the renderer (us) queues saves.
    std::unordered_map<glm::ivec2, int, IVec2Hash> savesInFlight;
    {
        std::lock_guard<std::mutex> lock(m_chunkSaveMutex);
        savesInFlight = m_savesInFlight;
    }

    // Make list of chunks to load
    std::vector<glm::ivec2> chunksToLoad;
    {
        for (int dx = -m_viewDist; dx <= m_viewDist; ++dx)
        {
            for (int dz = -m_viewDist; dz <= m_viewDist; ++dz)
            {
                // If chunk is outside the view distance, skip
                if (dx * dx + dz * dz > m_viewDist * m_viewDist)
                    continue;

                // Candidate chunk coord to load
                glm::ivec2 chunkCoord = { playerChunkCoord.x + dx, playerChunkCoord.y + dz };

                // If chunk coord isn't present, push to load list
                // But if the coord is present in save in-flight list - if coord 
                // is queued for saving or in process of saving to disk, then defer
                if (!chunks.count(chunkCoord) && !savesInFlight.count(chunkCoord))
                    chunksToLoad.push_back(chunkCoord);
            }
        }
    }

	// Sort based on the distance to player - closer chunks get loaded first for better player experience
    std::sort(chunksToLoad.begin(), chunksToLoad.end(), [&](glm::ivec2 a, glm::ivec2 b) { return distSq(a) < distSq(b); });

    // Actually load
    {
        std::lock_guard<std::mutex> lockQ(m_chunkLoadJobMutex);

         // Coords queued for an earlier position that are now out of view would still be generated,
         // committed, and unloaded again on the next pass: drop them. A coord still in the queue was
         // never popped, so no worker has it and its reservation can go too (it may be re-queued later).
         std::deque<glm::ivec2> kept;
         
         for (glm::ivec2 c : m_chunkLoadJobQueue)
         {
             if (distSq(c) <= m_viewDist * m_viewDist)
                 kept.push_back(c);
             else
                 m_chunkLoadReservations.erase(c);
         }

         // Out-of-range chunks have been removed from the queue.
         // Queue new chunks within render distance.
         m_chunkLoadJobQueue.swap(kept);

         for (auto& chunkCoord : chunksToLoad)
         {
             // Already queued: skip
             if (m_chunkLoadReservations.count(chunkCoord))
                 continue;

             // Queue the coord of the to-be-loaded chunk
             m_chunkLoadJobQueue.push_back(chunkCoord);
             m_chunkLoadReservations.insert(chunkCoord);

             // Old entries were sorted around the old position: re-sort the whole queue nearest-first
             std::sort(m_chunkLoadJobQueue.begin(), m_chunkLoadJobQueue.end(), [&](glm::ivec2 a, glm::ivec2 b) { return distSq(a) < distSq(b); });
         }

         m_chunkLoadJobCV.notify_all();
    }
}

void World::CommitGeneratedChunks()
{
    // Move the chunks from the staging region (done by loading workers)
    // to local main thread memory - directly accessing staging region leads to data races
    std::unordered_map<glm::ivec2, std::unique_ptr<Chunk>, IVec2Hash> queued;
    {
        std::lock_guard<std::mutex> lock(m_generatedChunkStagingMutex);
        queued.swap(m_generatedChunkStaging);
    }

    // Actually move to the core chunk data
    // Mark the chunks dirty for meshing
    for (auto& [coord, chunkPtr] : queued)
    {
        static constexpr glm::ivec2 NEIGHBORING_CHUNK_OFFSET[] = {
            {1, 0}, {-1, 0}, {0, 1}, {0, -1},
            {1, 1}, {1, -1}, {-1, 1}, {-1, -1}
        };

        chunkPtr->modified = false;
        chunkPtr->unsaved = false;
        chunkPtr->dirty = true;

        chunks[coord] = std::move(chunkPtr);
		m_chunkMeshes.try_emplace(coord);   // default construct mesh for this chunk
        m_waterMeshes.try_emplace(coord);

        // Seed this chunk's light from its 4 axial neighbors
        // Add current chunk
        m_lightingSystem.InitChunkLight(chunks.find(coord)->second.get());

        // Neighbors must NOT be re-initialized
        m_worldPhysics.OnChunkLoaded(*chunks.find(coord)->second);

        // Dirty all 8 neighbors now that this chunk is in the live map: they may have been
        // meshed with a null pointer for it, so they rebuild with real neighbor data

        for (auto& off : NEIGHBORING_CHUNK_OFFSET)
        {
            auto neighboringChunk = chunks.find(coord + off);
            
            if (neighboringChunk != chunks.end())
                neighboringChunk->second->dirty = true;
        }

        /*
         * Release the chunk from chunk reservations only AFTER loading and staging is complete
         *
         * m_chunkLoadReservations prevents the main thread from re-scheduling
         * a coord that is already in-flight (queued or sitting in staging)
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

        m_chunkLoadReservations.erase(coord);
    }

    // Drain border seeds NOW so SyncRenderer meshes fully lit chunks (no dark first mesh, no double mesh),
    // and so the lighting queues never carry Chunk* across next frame's unload
    if(!queued.empty())
        m_lightingSystem.Update();
}

void World::SyncRenderer()
{
    auto getChunkFromChunkCoords = [&](glm::ivec2 c) -> Chunk* {
        auto it = chunks.find(c);
        return it != chunks.end() ? it->second.get() : nullptr;
    };

    // Phase 1: Enqueue dirty chunks to mesh workers
    // There are two places where sorting chunks on player position is important: (1) Here in phase 1, and (2) in phase 2 (few lines down below)
    // (1) Sort chunks relative to player in this phase as we prioritize to mesh the chunks nearest to player to load closer chunks faster.
    // Collected and sorted BEFORE taking the locks: `chunks` and `dirty` are renderer-only, and while the
    // locks are held no mesh worker can pop a job or release its guards
    std::vector<glm::ivec2> chunksPosSortedToPlayer;
    chunksPosSortedToPlayer.reserve(chunks.size());

    for (auto& [pos, c] : chunks)
        if (c->dirty)
            chunksPosSortedToPlayer.push_back(pos);

    // Sort relative to player
    std::sort(chunksPosSortedToPlayer.begin(), chunksPosSortedToPlayer.end(), [&](glm::ivec2 a, glm::ivec2 b) {
        const glm::ivec2 da = a - m_playerChunk, db = b - m_playerChunk;
        return da.x * da.x + da.y * da.y < db.x * db.x + db.y * db.y;
    });

    int jobsPushed = 0;
    {
        std::lock_guard<std::mutex> lockQ(m_meshJobMutex);
        std::lock_guard<std::mutex> lockR(m_chunkMeshUsageGuardMutex);

        for (const glm::ivec2& chunkPos : chunksPosSortedToPlayer)
        {
            Chunk* chunk = chunks.find(chunkPos)->second.get();

            // Only mesh dirty chunks
            if (!chunk->dirty)
                continue;

            // Skip if already present
            if (m_chunkMeshUsageGuards.count(chunkPos))
                continue;

            // Protect coord (and +8 neighbors) from unload/deletion later by the main thread
            m_chunkMeshUsageGuards[chunkPos]++;
            for (auto& neighborPos : GUARDED_NEIGHBORS)
                ++m_chunkMeshUsageGuards[chunkPos + neighborPos];    // We check if this coord is present in worker thread, no need to check now

            // Do this to ensure the worker thread can access the chunk data without worrying about concurrent deletion by the main thread
            // ChunkMeshBuilder reads neighbor chunks for face culling, AO and light at chunk borders
            MeshJob job;
            job.coord = chunkPos;
            job.chunk = chunk;
            job.nPX    = getChunkFromChunkCoords(chunkPos + glm::ivec2{ 1,  0 });
            job.nNX    = getChunkFromChunkCoords(chunkPos + glm::ivec2{-1,  0 });
            job.nPZ    = getChunkFromChunkCoords(chunkPos + glm::ivec2{ 0,  1 });
            job.nNZ    = getChunkFromChunkCoords(chunkPos + glm::ivec2{ 0, -1 });
            job.nPX_PZ = getChunkFromChunkCoords(chunkPos + glm::ivec2{ 1,  1 });   // (+X, +Z)
            job.nPX_NZ = getChunkFromChunkCoords(chunkPos + glm::ivec2{ 1, -1 });   // (+X, -Z)
            job.nNX_PZ = getChunkFromChunkCoords(chunkPos + glm::ivec2{-1,  1 });   // (-X, +Z)
            job.nNX_NZ = getChunkFromChunkCoords(chunkPos + glm::ivec2{-1, -1 });   // (-X, -Z)

            m_meshJobQueue.push(job);
            chunk->dirty = false;
            ++jobsPushed;
        }
    }

    // Wake up workers only if there's a job, if only one job was queued,
    // notify one worker else notify all workers and pick up jobs
    if (jobsPushed == 1)
        m_meshJobCV.notify_one();
    else if(jobsPushed > 1)
        m_meshJobCV.notify_all();

    // Phase 2: Drain mesh staging, move the meshes from the staging region to local main thread memory
    // (2) Sort chunks relative to player here as well since the relative ordering done by sorting last time might have changed
    // now due to different mesh workers
    
    // Drain the nearest chunks to player
    auto drainNearest = [&](auto& staging, auto& out) {
        std::vector<glm::ivec2> ready;
        ready.reserve(staging.size());

        for (auto& [c, _] : staging)
            ready.push_back(c);

        // Everything staged is uploaded this frame, nearest first
        std::sort(ready.begin(), ready.end(), [&](const glm::ivec2& a, const glm::ivec2& b) {
            const glm::ivec2 da = a - m_playerChunk, db = b - m_playerChunk;
            return da.x * da.x + da.y * da.y < db.x * db.x + db.y * db.y;
        });

        // Upload
        for (const glm::ivec2& c : ready)
        {
            auto it = staging.find(c);
            out.push_back({ it->first, std::move(it->second) });
            staging.erase(it);
        }
    };

    std::vector<std::pair<glm::ivec2, std::vector<Vertex>>> meshUploads, waterMeshUploads;
    {
        std::lock_guard<std::mutex> lock(m_meshStagingMutex);
        drainNearest(m_meshStaging, meshUploads);
        drainNearest(m_waterMeshStaging, waterMeshUploads);
    }

    // Phase 3: Upload meshes to the GPU
    // Non-water pass
    for (auto& [coord, verts] : meshUploads)
    {
        auto it = m_chunkMeshes.find(coord);
        if (it != m_chunkMeshes.end())
            it->second.Upload(verts);
    }

    // Water pass
    for (auto& [coord, verts] : waterMeshUploads)
    {
        auto it = m_waterMeshes.find(coord);
        if (it != m_waterMeshes.end())
            it->second.Upload(verts);
    }
}

void World::DrawAll(const glm::mat4& proj, const glm::mat4& view)
{
    if (!m_chunkShader)
        return;

    m_chunkShader->use();

    // Bind textures once — shared across all chunk draw calls
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_atlasTexture);

    // Extract frustum planes
    m_frustum.Extract(proj * view);

    // Draw all meshes (computed earlier)
    for (auto& [chunkPos, mesh] : m_chunkMeshes)
    {
        glm::vec3 minP = { chunkPos.x * CX,    0,  chunkPos.y * CZ };
        glm::vec3 maxP = { chunkPos.x * CX + CX, CY, chunkPos.y * CZ + CZ };

        // Implement frustum culling
        if (!m_frustum.ContainsAABB(minP, maxP))
            continue;

        mesh.Draw();
    }

    glEnable(GL_BLEND);
    glDepthMask(GL_FALSE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // Since depth writes are off, blend order is now draw order: nearer water gets painted
    // over farther water. Per chunk sort is enough because water-water faces are culled
    const glm::vec3 camPos = glm::vec3(glm::inverse(view)[3]);

    m_waterDrawList.clear();
    for (auto& [chunkPos, mesh] : m_waterMeshes)
    {
        if (!mesh.vertexCount)
            continue;

        const glm::vec3 minP = { chunkPos.x * CX, 0, chunkPos.y * CZ };
        const glm::vec3 maxP = { chunkPos.x * CX + CX, CY, chunkPos.y * CZ + CZ };

        if (!m_frustum.ContainsAABB(minP, maxP))
            continue;

        const glm::vec2 center = { chunkPos.x * CX + CX * 0.5f, chunkPos.y * CZ + CZ * 0.5f };
        const glm::vec2 d = center - glm::vec2(camPos.x, camPos.z);
        m_waterDrawList.push_back({ glm::dot(d, d), &mesh });
    }

    std::sort(m_waterDrawList.begin(), m_waterDrawList.end(),
        [](const auto& a, const auto& b) { return a.first > b.first; });
    
    for (const auto& [dist2, mesh] : m_waterDrawList)
        mesh->Draw();

    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}


// ----- Multithreading ------------------------------------------------
// Start and Stop workers
void World::StartChunkLoadWorkers(int count)
{
    m_shutdown = false;
    for (int i = 0; i < count; ++i)
        m_chunkLoadWorkers.emplace_back([this] { ChunkLoadWorkerLoop(); });
}

void World::StartMeshWorkers(int count)
{
    for (int i = 0; i < count; ++i)
        m_meshWorkers.emplace_back([this] { MeshWorkerLoop(); });
}

void World::StopAllWorkers()
{
    // Initiate shutdown
    { std::lock_guard<std::mutex> l(m_chunkLoadJobMutex); m_shutdown = true; }
    { std::lock_guard<std::mutex> l(m_meshJobMutex); }
    { std::lock_guard<std::mutex> l(m_chunkSaveMutex); }

    // Wake all sleeping workers so they exit
    m_chunkLoadJobCV.notify_all();
    m_chunkSaveCV.notify_all();
    m_meshJobCV.notify_all();

    // Join the save worker
    if (m_chunkSaveWorker.joinable())
        m_chunkSaveWorker.join();

    // Join mesh workers
    for (auto& t : m_meshWorkers)
        if (t.joinable())
            t.join();

    m_meshWorkers.clear();

    // Join chunk load workers
    for (auto& t : m_chunkLoadWorkers)
        if (t.joinable())
            t.join();

    m_chunkLoadWorkers.clear();
}

// Worker loops
void World::ChunkLoadWorkerLoop()
{
    while (true)
    {
        // Get the coord of the chunk to be loaded safely
        glm::ivec2 coord;
        {
            std::unique_lock<std::mutex> lock(m_chunkLoadJobMutex);
            m_chunkLoadJobCV.wait(lock, [&] {         // Wakeup when queue is NOT empty or when shutdown triggered
                return !m_chunkLoadJobQueue.empty() || m_shutdown;
            });

            if (m_shutdown)         // Abort immediately on shutdown; unbuilt chunks can be safely discarded
                break;

            coord = m_chunkLoadJobQueue.front();
            m_chunkLoadJobQueue.pop_front();
        }

        // Fill into worker-local chunk
        auto chunk = std::make_unique<Chunk>(coord);                  // Make this on heap

        // No need to lock this, no shared resource used in this function
        const auto t0 = std::chrono::steady_clock::now();
        bool fromDisk = FillChunk(*chunk, coord);
        chunk->fromDisk = fromDisk;
        const auto t1 = std::chrono::steady_clock::now();

        // Initialize lighting
        LightingSystem::BuildLocalLight(*chunk);
        const auto t2 = std::chrono::steady_clock::now();

        using Ms = std::chrono::duration<float, std::milli>;
        JobSink(fromDisk ? Job::DiskLoad : Job::Terrain).Push(Ms(t1 - t0).count());
        JobSink(Job::Light).Push(Ms(t2 - t1).count());

        // Move the chunk to staged section and remove the coord from queue
        {
            std::lock_guard<std::mutex> lock(m_generatedChunkStagingMutex);
            m_generatedChunkStaging[coord] = std::move(chunk);        // Constant-time operation, just moving the unique_ptr
        }
    }
}

void World::MeshWorkerLoop()
{
    std::vector<Vertex> opaqueVerts;
    std::vector<Vertex> waterVerts;
    opaqueVerts.reserve(CX * CZ * 64);
    waterVerts.reserve(CX * CZ);

    while (true)
    {
        // Contains information about chunk coord, pointers to 
        // current chunk and all its 8 neighbors 
        // (no need to access map, this results in reduced hashing)

		// 1. Obtain chunk to mesh
        MeshJob job;
        {
            std::unique_lock<std::mutex> lock(m_meshJobMutex);
            m_meshJobCV.wait(lock, [&] {          // Wake on a job or on shutdown
                return !m_meshJobQueue.empty() || m_shutdown;
            });

            // Exit on shutdown even with work left: a mesh that is never drawn needs no building
            if (m_shutdown)
                break;

            // Pop out a mesh job from the queue for further processing: generate mesh
            job = m_meshJobQueue.front();
            m_meshJobQueue.pop();
        }

        // 2. Now chunk coord is owned, build the vertices
        {
            opaqueVerts.clear();
            waterVerts.clear();

            if (job.chunk)
            {
                auto t0 = std::chrono::steady_clock::now();
                ChunkMeshBuilder::Build(
                    *job.chunk,
                    job.nPX, job.nNX,
                    job.nPZ, job.nNZ,
                    job.nPX_PZ, job.nPX_NZ,
                    job.nNX_PZ, job.nNX_NZ,
                    opaqueVerts, waterVerts
                );
                JobSink(Job::Mesh).Push(std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count());
            }
        }

        // 3. Push built vertices to staging
        {
            std::lock_guard<std::mutex> lock(m_meshStagingMutex);

            std::vector<Vertex> toStageOpaqueVerts;
            toStageOpaqueVerts.swap(opaqueVerts);

            std::vector<Vertex> toStageWaterVerts;
            toStageWaterVerts.swap(waterVerts);

            m_meshStaging[job.coord] = std::move(toStageOpaqueVerts);
            m_waterMeshStaging[job.coord] = std::move(toStageWaterVerts);
        }

        // 4. Decrement refcounts, so that the chunk can be unloaded (unguard now)
        {
            std::lock_guard<std::mutex> lock(m_chunkMeshUsageGuardMutex);

            // Decrement coord itself
            m_chunkMeshUsageGuards[job.coord]--;
            if (m_chunkMeshUsageGuards[job.coord] == 0)
                m_chunkMeshUsageGuards.erase(job.coord);

            // Decrement neighbors
            for (auto& neighborPos : GUARDED_NEIGHBORS)
            {
                glm::ivec2 nb = job.coord + neighborPos;
                auto it = m_chunkMeshUsageGuards.find(nb);
                if (it != m_chunkMeshUsageGuards.end())
                {
                    (it->second)--;
                    if (it->second <= 0)
                        m_chunkMeshUsageGuards.erase(it->first);
                }
            }
        }
    }
}

void World::SaveWorkerLoop()
{
    std::queue<SaveJob> batch;

    while (true)
    {
        // Take EVERYTHING queued in one lock: an autosave burst or a fast flight costs one
        // wake-up and one lock, not one per chunk
        {
            std::unique_lock<std::mutex> lock(m_chunkSaveMutex);
            m_chunkSaveCV.wait(lock, [&] {                       // Wakeup when queue is NOT empty or when shutdown triggered
                return !m_chunkSaveQueue.empty() || m_shutdown;
                });

            if (m_shutdown && m_chunkSaveQueue.empty())
                break;

            batch.swap(m_chunkSaveQueue);                        // m_chunkSaveQueue is now empty
        }

        // FIFO within the batch, and batches in order: two snapshots of one chunk land oldest-first
        while (!batch.empty())
        {
            SaveJob job = std::move(batch.front());
            batch.pop();

            const auto t0 = std::chrono::steady_clock::now();
            WriteBlocks(job.coord, *job.blocks);
            const auto t1 = std::chrono::steady_clock::now();
            JobSink(Job::DiskSave).Push(std::chrono::duration<float, std::milli>(t1 - t0).count());

            // Release only once this job is on disk. Per job, not per batch, so a reload of
            // an early chunk isn't held back by the rest of the batch
            std::lock_guard<std::mutex> lock(m_chunkSaveMutex);
            if (auto it = m_savesInFlight.find(job.coord); it != m_savesInFlight.end() && --it->second == 0)
                m_savesInFlight.erase(it);
        }
    }
}

void World::SetViewDistance(int chunks)
{
    m_viewDist = std::clamp(chunks, MIN_VIEW_DIST, MAX_VIEW_DIST);
    m_unloadDist = m_viewDist + UNLOAD_GAP;

    // UpdateChunkStreaming skips its full pass while the player stays in one chunk and everything
    // in view is loaded, which is exactly the case after shrinking: force one pass to unload
    // as if the player had just crossed a border
    m_lastPlayerChunk = { INT_MAX, INT_MAX };
}

World::MemoryStats World::GetMemoryStats() const
{
    MemoryStats m;
    m.chunks = chunks.size();
    m.chunkBytes = chunks.size() * sizeof(Chunk);

    // GPU vertex buffers
    for (const auto& [_, mesh] : m_chunkMeshes)
        m.meshBytes += static_cast<size_t>(mesh.vertexCount) * sizeof(Vertex);
    for (const auto& [_, mesh] : m_waterMeshes)
        m.meshBytes += static_cast<size_t>(mesh.vertexCount) * sizeof(Vertex);

    return m;
}

World::QueueDepths World::GetQueueDepths()
{
    QueueDepths d;
    { std::lock_guard<std::mutex> lock(m_chunkLoadJobMutex); d.load = static_cast<int>(m_chunkLoadJobQueue.size()); }
    { std::lock_guard<std::mutex> lock(m_meshJobMutex); d.mesh = static_cast<int>(m_meshJobQueue.size()); }
    { std::lock_guard<std::mutex> lock(m_meshStagingMutex); d.meshStaged = static_cast<int>(m_meshStaging.size()); }
    { std::lock_guard<std::mutex> lock(m_chunkSaveMutex); d.save = static_cast<int>(m_savesInFlight.size()); }


    return d;
}