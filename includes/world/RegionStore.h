#pragma once
#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <optional>

// Stores opaque chunk blobs (ChunkCodec output) in region files of 32x32 chunks.
// Knows nothing about blocks: it only maps chunk coord -> bytes
//
// File  saves/region/r.<rx>.<rz>.cgr
//   sector 0     prologue: "CGRG", u16 version, zero padding
//   sector 1-2   table: 1024 x { u32 firstSector, u32 byteLength }, index = lz*32 + lx, firstSector 0 = absent
//   sector 3..   blobs, each starting on a sector boundary, padded to whole sectors
class RegionStore
{
public:
	static constexpr int	  REGION_SHIFT = 5;			// 32 chunks per side
	static constexpr int	  REGION_SIDE = 1 << REGION_SHIFT;
	static constexpr int	  ENTRIES = REGION_SIDE * REGION_SIDE;
	static constexpr size_t	  SECTOR = 4096;
	static constexpr uint32_t FIRST_DATA_SECTOR = 3;
	static constexpr uint16_t VERSION = 1;
	static constexpr size_t   MAX_OPEN = 16;			// LRU cap on open file handles

	explicit RegionStore(std::filesystem::path dir);
	~RegionStore();

	RegionStore(const RegionStore&) = delete;
	RegionStore& operator=(const RegionStore&) = delete;

	// Retrieves a chunk blob from the chunk coords provided, a false return value means not stored or unreadable
	//[[nodiscard]] bool Read(glm::ivec2 chunkPos, std::vector<uint8_t>& out);

	// nullopt = nothing usable on disk (never saved, broken region, I/O error): the caller generates
	[[nodiscard]] std::optional<std::vector<uint8_t>> Read(glm::ivec2 chunkPos);

	// Copy-on-write store of one blob, a false return means IO error
	bool Write(glm::ivec2 chunkPos, const std::vector<uint8_t>& blob);

private:
	// Represents the location of one saved chunk inside a region file
	struct Entry
	{
		uint32_t firstSector = 0;		// sector number of where this encoded blob lies within the region file
		uint32_t byteLength = 0;		// number of bytes occupied by encoded blob
	};

	// The in-memory representation of an open region file
	struct Region
	{
		std::fstream file;
		std::array<Entry, ENTRIES> table{};
		std::vector<bool> used;				// one per sector in the file; rebuilt from the table on open, never stored - 0,1 & 2 are always true (for header and table)
		uint64_t lastUse = 0;				// for LRU cache
		bool broken = false;				// bad magic/version: never written, so foreign or newer data is never destroyed
	};

	/** Return region pointer if open, else open and cache if not loaded into memory previously.
	  * Or, create a new region if the region doesn't exist in memory or disk (if create is true).
	  * Return nullptr if the region doesn't exist in memory or disk or it opening/creating fails.
	  * Ensure m_mutex is held before calling. */
	Region* Get(glm::ivec2 region, bool create);

	// Load a region file from disk into cache
	bool Load(Region& r, const std::filesystem::path& path);
	
	// Removes the region with oldest timestamp in memory
	void EvictOldest();

	// Merge 2 32-bit coords into one 64-bit int
	static uint64_t Key(glm::ivec2 v) noexcept { return (uint64_t(uint32_t(v.x)) << 32) | uint32_t(v.y); }
	
	// Return filename string for a given region coord
	std::filesystem::path PathOf(glm::ivec2 region) const;

	std::mutex m_mutex;
	const std::filesystem::path m_dir;
	std::unordered_map<uint64_t, std::unique_ptr<Region>> m_open;	// region files currently open and cached
	std::unordered_set<uint64_t> m_onDisk;							// regions that exist on disk: a generated chunk's lookup costs no syscall
	uint64_t m_clock = 0;											// LRU stamp
};