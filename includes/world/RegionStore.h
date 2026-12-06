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
	static constexpr int	  ENTRIES = REGION_SIDE * REGION_SHIFT;
	static constexpr size_t	  SECTOR = 4096;
	static constexpr uint32_t FIRST_DATA_SECTOR = 3;
	static constexpr uint16_t VERSION = 1;
	static constexpr size_t   MAX_OPEN = 16;			// LRU cap on open file handles

	explicit RegionStore(std::filesystem::path dir);
	~RegionStore();

	RegionStore(const RegionStore&) = delete;
	RegionStore& operator=(const RegionStore&) = delete;

	// Copies the stored blob int 'out'. A false return value means not stored or unreadable.
	[[nodiscard]] bool Read(glm::ivec2 chunk, std::vector<uint8_t>& out);

	// Copy-on-write store of one blob. A false return means IO error.
	bool Write(glm::ivec2 chunk, const std::vector<uint8_t>& blob);

private:
	struct Entry { uint32_t firstSector = 0; uint32_t byteLength = 0; };

	struct Region
	{
		std::fstream file;
		std::array<Entry, ENTRIES> table{};
		std::vector<bool> used;				// one per sector in the file; rebuilt from the table on open, never stored
		uint64_t lastUse = 0;
		bool broken = false;				// bad magic/version: never written, so foreign or newer data is never destroyed
	};

	Region* Get(glm::ivec2 region, bool create);	// m_mutex held
	bool	Load(Region& r, const std::filesystem::path& path);
	void	EvictOldest();

	static uint64_t Key(glm::ivec2 v) noexcept { return (uint64_t(uint32_t(v.x)) << 32) | uint32_t(v.y); }
	std::filesystem::path PathOf(glm::ivec2 region) const;

	std::mutex m_mutex;
	const std::filesystem::path m_dir;
	std::unordered_map<uint64_t, std::unique_ptr<Region>> m_open;
	std::unordered_set<uint64_t> m_onDisk;			// regions that exist: a generated chunk's lookup costs no syscall
	uint64_t m_clock = 0;							// LRU stamp
};