#include "World/RegionStore.h"
#include "world/ChunkCodec.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <iostream>
#include <string>

namespace
{
	constexpr char MAGIC[4] = { 'C', 'G', 'R', 'G' };
	constexpr std::size_t HEADER_BYTES = RegionStore::FIRST_DATA_SECTOR * RegionStore::SECTOR;

	void Put32(uint8_t* p, uint32_t v)
	{
		p[0] = uint8_t(v);
		p[1] = uint8_t(v >> 8);
		p[2] = uint8_t(v >> 16);
		p[3] = uint8_t(v >> 24);
	}

	uint32_t Get32(const uint8_t* p)
	{
		return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
	}

	// `>>` and `&` on negatives are floor-division and modulo in C++20 two's complement;
	// `/ 32` would put chunk -1 into region 0
	glm::ivec2 RegionOf(glm::ivec2 c)
	{
		return { c.x >> RegionStore::REGION_SHIFT, c.y >> RegionStore::REGION_SHIFT };
	}

	int IndexOf(glm::ivec2 c)
	{ 
		return (c.y & (RegionStore::REGION_SIDE - 1)) * RegionStore::REGION_SIDE + (c.x & (RegionStore::REGION_SIDE - 1));
	}

	size_t SectorsFor(size_t bytes)
	{
		return (bytes + RegionStore::SECTOR - 1) / RegionStore::SECTOR;
	}

	std::streamoff TableOffset(int index)
	{ 
		return std::streamoff(RegionStore::SECTOR + size_t(index) * 8);
	}

	// Exactly "r.<int>.<int>". from_chars: no locale, no exceptions, and MSVC's /sdl (on in this
	// project) doesn't reject it the way it rejects sscanf (C4996 as error)
	bool ParseRegionStem(const std::string& s, int& rx, int& rz)
	{
		if (s.size() < 5 || s[0] != 'r' || s[1] != '.')
			return false;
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
	std::error_code ec;
	std::filesystem::create_directories(m_dir, ec);

	// One directory scan at startup instead of one failed open() per generated chunk load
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

bool RegionStore::Load(Region& r, const std::filesystem::path& path)
{
    r.file.open(path, std::ios::in | std::ios::out | std::ios::binary);
    if (!r.file)
        return false;

    std::vector<uint8_t> header(HEADER_BYTES);
    r.file.read(reinterpret_cast<char*>(header.data()), std::streamsize(header.size()));

    if (!r.file || std::memcmp(header.data(), MAGIC, 4) != 0 || (header[4] | (header[5] << 8)) != VERSION)
    {
        std::cerr << "Region file has bad header, ignoring it (not overwritten): " << path << '\n';
        r.broken = true;
        return true;
    }

    r.file.seekg(0, std::ios::end);
    const size_t fileSectors = size_t(r.file.tellg()) / SECTOR;    // a torn tail (partial sector) is ignored
    r.used.assign(std::max<size_t>(fileSectors, FIRST_DATA_SECTOR), false);
    std::fill_n(r.used.begin(), FIRST_DATA_SECTOR, true);

    for (int i = 0; i < ENTRIES; ++i)
    {
        Entry e{ Get32(&header[SECTOR + i * 8]), Get32(&header[SECTOR + i * 8 + 4]) };
        if (e.firstSector == 0)
            continue;

        // Validate before trusting: an entry past EOF, inside the header, oversized or overlapping
        // another entry is dropped (that chunk regenerates) instead of reading garbage later
        const size_t n = SectorsFor(e.byteLength);
        bool ok = e.firstSector >= FIRST_DATA_SECTOR && e.byteLength > 0 && e.byteLength <= ChunkCodec::MAX_BLOB_SIZE
            && size_t(e.firstSector) + n <= fileSectors;
        for (size_t s = 0; ok && s < n; ++s)
            ok = !r.used[e.firstSector + s];

        if (!ok)
        {
            std::cerr << "Region " << path << ": dropping bad table entry " << i << '\n';
            continue;
        }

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

    if (auto it = m_open.find(key); it != m_open.end())
    {
        it->second->lastUse = ++m_clock;
        return it->second.get();
    }

    const bool exists = m_onDisk.count(key) != 0;
    if (!exists && !create)
        return nullptr;                         // the common case for generated chunks: no syscall at all

    const auto path = PathOf(region);

    if (!exists)
    {
        // New region: build the empty header in a temp file, then rename it into place.
        // A crash mid-creation leaves only a stray .tmp (ignored, overwritten next time), never a
        // half-written .cgr that would fail the header check and block that region forever.
        // (Found by the kill test: writing the .cgr directly did exactly that)
        auto tmp = path;
        tmp += ".tmp";
        {
            std::ofstream init(tmp, std::ios::binary | std::ios::trunc);
            std::vector<uint8_t> header(HEADER_BYTES, 0);
            std::memcpy(header.data(), MAGIC, 4);
            header[4] = uint8_t(VERSION); header[5] = uint8_t(VERSION >> 8);
            init.write(reinterpret_cast<const char*>(header.data()), std::streamsize(header.size()));
            if (!init.flush())
            {
                std::cerr << "Failed to create region file: " << tmp << '\n';
                return nullptr;
            }
        }   // close before rename: Windows refuses to rename an open file

        std::error_code ec;
        std::filesystem::rename(tmp, path, ec);
        if (ec)
        {
            std::cerr << "Failed to create region file: " << path << " (" << ec.message() << ")\n";
            return nullptr;
        }
        m_onDisk.insert(key);
    }

    if (m_open.size() >= MAX_OPEN)
        EvictOldest();

    auto r = std::make_unique<Region>();
    if (!Load(*r, path))
    {
        std::cerr << "Failed to open region file: " << path << '\n';
        return nullptr;
    }

    r->lastUse = ++m_clock;
    return m_open.emplace(key, std::move(r)).first->second.get();
}

bool RegionStore::Read(glm::ivec2 chunk, std::vector<uint8_t>& out)
{
    std::lock_guard lock(m_mutex);

    Region* r = Get(RegionOf(chunk), false);
    if (!r || r->broken)
        return false;

    const Entry e = r->table[IndexOf(chunk)];
    if (e.firstSector == 0)
        return false;

    out.resize(e.byteLength);
    r->file.clear();
    r->file.seekg(std::streamoff(e.firstSector) * std::streamoff(SECTOR));
    r->file.read(reinterpret_cast<char*>(out.data()), std::streamsize(e.byteLength));
    if (!r->file)
    {
        r->file.clear();
        return false;
    }
    return true;
}

bool RegionStore::Write(glm::ivec2 chunk, const std::vector<uint8_t>& blob)
{
    if (blob.empty() || blob.size() > ChunkCodec::MAX_BLOB_SIZE)
        return false;

    std::lock_guard lock(m_mutex);

    Region* r = Get(RegionOf(chunk), true);
    if (!r || r->broken)
        return false;

    const int index = IndexOf(chunk);
    const Entry old = r->table[index];
    const size_t n = SectorsFor(blob.size());

    // First fit among free sectors. The old copy is still marked used, so it can never be the target
    size_t start = r->used.size();
    for (size_t s = FIRST_DATA_SECTOR, run = 0; s < r->used.size(); ++s)
    {
        run = r->used[s] ? 0 : run + 1;
        if (run == n) { start = s + 1 - n; break; }
    }
    if (start + n > r->used.size())
        r->used.resize(start + n, false);   // append at EOF (start == old size, so the file has no gap)

    // 1. Blob into free sectors, padded to whole sectors so EOF stays sector-aligned for the next append
    static const std::array<char, SECTOR> ZEROS{};
    r->file.clear();
    r->file.seekp(std::streamoff(start) * std::streamoff(SECTOR));
    r->file.write(reinterpret_cast<const char*>(blob.data()), std::streamsize(blob.size()));
    r->file.write(ZEROS.data(), std::streamsize(n * SECTOR - blob.size()));

    // flush() = hand to the OS NOW, so the blob reaches the OS before the table entry that points at it.
    // Without it both sit in the stream buffer and could reach the OS in any order
    r->file.flush();

    // 2. Commit point: the 8-byte entry
    uint8_t entry[8];
    Put32(entry, uint32_t(start));
    Put32(entry + 4, uint32_t(blob.size()));
    r->file.seekp(TableOffset(index));
    r->file.write(reinterpret_cast<const char*>(entry), 8);
    r->file.flush();

    if (!r->file)
    {
        // Disk full etc. Whether or not the entry landed, the file is consistent; the in-memory view
        // may not be, so drop it: the next access reloads and re-validates from disk
        std::cerr << "Region write failed for chunk " << chunk.x << "," << chunk.y << '\n';
        m_open.erase(Key(RegionOf(chunk)));
        return false;
    }

    // 3. Only now is the old copy garbage
    for (size_t s = 0; s < n; ++s)
        r->used[start + s] = true;
    if (old.firstSector != 0)
        for (size_t s = 0; s < SectorsFor(old.byteLength); ++s)
            r->used[old.firstSector + s] = false;
    r->table[index] = { uint32_t(start), uint32_t(blob.size()) };

    return true;
}