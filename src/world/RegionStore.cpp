#include "world/RegionStore.h"
#include "world/ChunkCodec.h"
#include "debug/Log.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <string>
#include <utility>

namespace
{
    // File format identifier present in every starting sector of a region file, used for validation.
	constexpr char MAGIC[4] = { 'C', 'G', 'R', 'G' };

	constexpr std::size_t HEADER_BYTES = RegionStore::FIRST_DATA_SECTOR * RegionStore::SECTOR;  // size of reserved header area

    // Split a 32-bit integer into 4 bytes (in little-endian).
	void Put32(uint8_t* p, uint32_t v)
	{
		p[0] = uint8_t(v);
		p[1] = uint8_t(v >> 8);
		p[2] = uint8_t(v >> 16);
		p[3] = uint8_t(v >> 24);
	}

    // Reverse of Put32().
	uint32_t Get32(const uint8_t* p)
	{
		return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
	}

    // Convert chunk coords to region coords.
    // Arithmetic right shift maps negative chunk coordinates to the correct
    // floor-divided region. Bitwise AND extracts the local coordinate in [0, 31].
    // For example, chunk coordinate -1 belongs to region -1, not region 0.
	glm::ivec2 RegionOf(glm::ivec2 c)
	{
		return { c.x >> RegionStore::REGION_SHIFT, c.y >> RegionStore::REGION_SHIFT };
	}
    
    // Extracts the chunk's local X and Z coordinates inside the 32×32 region.
	int IndexOf(glm::ivec2 c)   
	{ 
		return (c.y & (RegionStore::REGION_SIDE - 1)) * RegionStore::REGION_SIDE + (c.x & (RegionStore::REGION_SIDE - 1));
	}

    // Returns how many sectors are required for a blob.
	size_t SectorsFor(size_t bytes)
	{
		return (bytes + RegionStore::SECTOR - 1) / RegionStore::SECTOR;
	}

    // Returns byte position of a particular chunk entry in the location table, each entry occupies 8 bytes.
	std::streamoff TableOffset(int index)
	{ 
		return std::streamoff(RegionStore::SECTOR + size_t(index) * 8);
	}

	// Exactly "r.<int>.<int>". from_chars: no locale, no exceptions, and MSVC's /sdl (on in this
	// project) doesn't reject it the way it rejects sscanf (C4996 as error).
	bool ParseRegionStem(const std::string& s, int& rx, int& rz)
	{
        // File name should be in the format: 'r.<integer>.<integer>'.
        // .cgn extension removed by .stem() at function call.
		if (s.size() < 5 || s[0] != 'r' || s[1] != '.')
			return false;

        // Parse first and second integers into rx and rz.
		const char* end = s.data() + s.size();
		const auto [p1, e1] = std::from_chars(s.data() + 2, end, rx);

		if (e1 != std::errc{} || p1 == end || *p1 != '.')
			return false;

		const auto [p2, e2] = std::from_chars(p1 + 1, end, rz);
		return e2 == std::errc{} && p2 == end;
	}
}

RegionStore::RegionStore(std::filesystem::path dir) : m_dir(std::move(dir))
{
    // Ensure directory exists, else create one.
	std::error_code ec;
	std::filesystem::create_directories(m_dir, ec);

	// Scan existing files in the directory, insert into m_onDisk if it's a cgr file.
	for (const auto& e : std::filesystem::directory_iterator(m_dir, ec))
	{
		if (e.path().extension() != ".cgr")
			continue;

		int rx = 0, rz = 0;

		if (ParseRegionStem(e.path().stem().string(), rx, rz))
			m_onDisk.insert(Key({ rx, rz }));
	}
}

RegionStore::~RegionStore()
{
	// fstream destructors flush & close
	std::lock_guard lock(m_mutex);
	m_open.clear();
}

bool RegionStore::Load(Region& r, const std::filesystem::path& path)
{
    r.file.open(path, std::ios::in | std::ios::out | std::ios::binary);
 
    if (!r.file)
        return false;
    
    // Read and validate headers
    std::vector<uint8_t> header(HEADER_BYTES);
    r.file.read(reinterpret_cast<char*>(header.data()), std::streamsize(header.size()));    

    if (!r.file || std::memcmp(header.data(), MAGIC, 4) != 0 || (header[4] | (header[5] << 8)) != VERSION)
    {
        Log::Warn("Region file has bad header, ignoring it (not overwritten): {}", path.string());

        r.broken = true;
        return true;     // file opened successfully but the metadata is inconsistent, return true
    }

    r.file.seekg(0, std::ios::end);     // jump to the end

    const std::streamoff fileBytes = r.file.tellg();
    
    if (!r.file || fileBytes < 0)
    {
        Log::Error("Failed to determine region file size: {}", path.string());
        return false;
    }

    const size_t fileSectors = static_cast<std::size_t>(fileBytes) / SECTOR;    // a torn tail (partial sector) is ignored

    // Mark first 3 sectors as reserved.
    r.used.assign(std::max<size_t>(fileSectors, FIRST_DATA_SECTOR), false);
    std::fill_n(r.used.begin(), FIRST_DATA_SECTOR, true);

    // Iterate over all 1024 table entries.
    for (int i = 0; i < ENTRIES; ++i)
    {
        Entry e{ Get32(&header[SECTOR + i * 8]), Get32(&header[SECTOR + i * 8 + 4]) };

        if (e.firstSector == 0)     // empty sector
            continue;

        // Validate before trusting: an entry past EOF, inside the header, oversized or overlapping
        // another entry is dropped (that chunk regenerates) instead of reading garbage later.
        const size_t n = SectorsFor(e.byteLength);

        bool ok = 
            e.firstSector >= FIRST_DATA_SECTOR &&           // chunk blob should not point to the reserved header
            e.byteLength > 0 &&                             // no empty blobs
            e.byteLength <= ChunkCodec::MAX_BLOB_SIZE &&    // blob should not have an unreasonably big size
            size_t(e.firstSector) + n <= fileSectors;       // said allocation should lie entirely within physically complete sectors
        
        // Detect overlapping allocations
        for (size_t s = 0; ok && s < n; ++s)
            ok = !r.used[e.firstSector + s];

        if (!ok)
        {
            Log::Warn("Region {}: dropping bad table entry {}", path.string(), i);
            continue;
        }

        // Mark valid sectors and retain the entry.
        for (size_t s = 0; s < n; ++s)
            r.used[e.firstSector + s] = true;

        r.table[i] = e;
    }

    r.file.clear();
    return true;
}

RegionStore::Region* RegionStore::Get(glm::ivec2 region, bool create)
{
    const uint64_t key = Key(region);

    // Check if region is already open - fast path.
    if (auto it = m_open.find(key); it != m_open.end())
    {
        it->second->lastUse = ++m_clock;
        return it->second.get();
    }

    // If not open, check if exists on disk.
    const bool exists = m_onDisk.contains(key);

    // If DNE and if creation is not allowed, just return.
    if (!exists && !create)
        return nullptr;                         // the common case for generated chunks: no syscall at all

    // Here: DNE but creation is allowed, so create a region and return.
    
    // Construct the path 
    std::filesystem::path path = PathOf(region);

    if (!exists)
    {
        // New region: build the empty header in a temp file, then rename it into place.
        // A crash mid-creation leaves only a stray .tmp (ignored, overwritten next time), never a
        // half-written .cgr that would fail the header check and block that region forever.
        auto tmp = path;
        tmp += ".tmp";
        {
            std::ofstream init(tmp, std::ios::binary | std::ios::trunc);
   
            std::vector<uint8_t> header(HEADER_BYTES, 0);

            std::memcpy(header.data(), MAGIC, 4);                               // copy magic header
            header[4] = uint8_t(VERSION); header[5] = uint8_t(VERSION >> 8);    // version

            init.write(reinterpret_cast<const char*>(header.data()), std::streamsize(header.size()));   // write header into tempfile

            if (!init.flush())
            {
                Log::Error("Failed to create region file: {}", tmp.string());
                return nullptr;
            }
        }   // close before rename: Windows refuses to rename an open file

        std::error_code ec;
        std::filesystem::rename(tmp, path, ec);

        if (ec)
        {
            Log::Error("Failed to create region file: {} ({})", path.string(), ec.message());
            return nullptr;
        }

        m_onDisk.insert(key);
    }

    if (m_open.size() >= MAX_OPEN)
        EvictOldest();

    // Allocate and load the region
    std::unique_ptr<Region> r = std::make_unique<Region>();

    if (!Load(*r, path))
    {
        Log::Error("Failed to open region file: {}", path.string());
        return nullptr;
    }

    // Update LRU and insert into cache.
    r->lastUse = ++m_clock;
    return m_open.emplace(key, std::move(r)).first->second.get();
}

std::optional<std::vector<uint8_t>> RegionStore::Read(glm::ivec2 chunkPos)
{
    std::lock_guard lock(m_mutex);

    Region* r = Get(RegionOf(chunkPos), false);

    if (!r || r->broken)
        return std::nullopt;

    const Entry e = r->table[IndexOf(chunkPos)];
    
    if (e.firstSector == 0)     // never saved
        return std::nullopt;

    std::vector<uint8_t> out(e.byteLength);

    r->file.clear();
    r->file.seekg(std::streamoff(e.firstSector) * std::streamoff(SECTOR));
    r->file.read(reinterpret_cast<char*>(out.data()), std::streamsize(e.byteLength));

    if (!r->file)
    {
        r->file.clear();
        Log::Warn("Region file failed for chunk {}, {}", chunkPos.x, chunkPos.y);
        return std::nullopt;
    }

    return out;     // moves into optional, no copy
}

bool RegionStore::Write(glm::ivec2 chunkPos, const std::vector<uint8_t>& blob)
{
    if (blob.empty() || blob.size() > ChunkCodec::MAX_BLOB_SIZE)
        return false;

    std::lock_guard lock(m_mutex);

    // Lock and get the owning region.
    Region* r = Get(RegionOf(chunkPos), true);

    if (!r || r->broken)
        return false;

    // Find the old allocation index and its entry.
    const int index = IndexOf(chunkPos);
    const Entry old = r->table[index];

    // Calculate the number of new sectors.
    const size_t n = SectorsFor(blob.size());

    // Find a contiguous free allocation
    std::size_t start = r->used.size();         // fallback to end if there's no enough contiguous free space in between
    for (std::size_t s = FIRST_DATA_SECTOR, run = 0; s < r->used.size(); ++s)
    {
        run = r->used[s] ? 0 : run + 1;

        if (run == n)
        { 
            start = s + 1 - n;
            break;
        }
    }

    // If there isn't enough contiguous space in between, resize to fit.
    if (start + n > r->used.size())
        r->used.resize(start + n, false);   // append at EOF (start == old size, so the file has no gap)

    // 1. Blob goes into free sectors, padded to whole sectors so EOF stays sector-aligned for the next append.
    static const std::array<char, SECTOR> ZERO_PADDING{};
    r->file.clear();
    r->file.seekp(std::streamoff(start) * std::streamoff(SECTOR));
    r->file.write(reinterpret_cast<const char*>(blob.data()), std::streamsize(blob.size()));
    r->file.write(ZERO_PADDING.data(), std::streamsize(n * SECTOR - blob.size()));

    // flush() = hand to the OS NOW, so the blob reaches the OS before the table entry that points at it.
    // Without it both sit in the stream buffer and could reach the OS in any order.
    r->file.flush();

    // 2. Commit point: the 8-byte entry in the table.
    uint8_t entry[8];
    Put32(entry, uint32_t(start));
    Put32(entry + 4, uint32_t(blob.size()));
    r->file.seekp(TableOffset(index));
    r->file.write(reinterpret_cast<const char*>(entry), 8);
    r->file.flush();

    if (!r->file)
    {
        // Disk full or another I/O error. The table entry may have been partially written,
        // so the cached state can no longer be trusted. Drop the region; the next access
        // reloads and validates its metadata from disk.
        Log::Error("Region write failed for chunk {},{}", chunkPos.x, chunkPos.y);
        m_open.erase(Key(RegionOf(chunkPos)));
        return false;
    }

    // 3. Only now is the old copy garbage.
    // Mark the newly added sectors used.
    for (std::size_t s = 0; s < n; ++s)
        r->used[start + s] = true;

    if (old.firstSector != 0)
    {
        // Old sector exists, mark the sectors unused.
        for (std::size_t s = 0; s < SectorsFor(old.byteLength); ++s)
            r->used[old.firstSector + s] = false;
    }

    // Update the table to point to the newly allocated sector.
    r->table[index] = { uint32_t(start), uint32_t(blob.size()) };

    return true;
}

std::filesystem::path RegionStore::PathOf(glm::ivec2 r) const
{
    return m_dir / ("r." + std::to_string(r.x) + "." + std::to_string(r.y) + ".cgr");
}

void RegionStore::EvictOldest()
{
    auto oldest = m_open.begin();
    for (auto it = m_open.begin(); it != m_open.end(); ++it)
        if (it->second->lastUse < oldest->second->lastUse)
            oldest = it;

    m_open.erase(oldest);
}