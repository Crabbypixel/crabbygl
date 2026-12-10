#pragma once
#include "world/Chunk.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vector>

// Turns a chunk's block array into a self-checking byte blob and back.
// The region file stores these blobs as opaque bytes; everything
// about "what is inside" lives here, so a new codec never touches the file format.
//
// Blob layout (little-endian, written byte by byte - never memcpy a struct: padding + endianness).
//   [0]     u8  codec      1 = RLE
//   [1]     u8  reserved   0
//   [2..3]  u16 reserved   0
//   [4..7]  u32 crc32      of the payload only
//   [8..11] u32 payloadLen bytes after this header
//   [12..]  payload
namespace ChunkCodec
{
	using Blocks = BlockArray;

	constexpr std::size_t HEADER_SIZE = 12;
	constexpr uint8_t CODEC_RLE = 1;

	// Worst case = every block differs from its neighbor: one 3-byte run per block.
	// Readers reject anything larger before allocating, so a garbage file can't request GBs.
	constexpr size_t MAX_BLOB_SIZE = HEADER_SIZE + 3 * size_t(CHUNK_VOLUME);
	
	// RLE on blocks
	[[nodiscard]] std::vector<uint8_t> Encode(const Blocks& blocks);

	[[nodiscard]] std::expected<void, std::string_view> Decode(std::span<const uint8_t> blob, Blocks& out);

	// Standard CRC-32 (zlib/PNG polynomial), so any external tool can verify a blob.
	[[nodiscard]] uint32_t Crc32(const uint8_t* data, std::size_t size) noexcept;
}