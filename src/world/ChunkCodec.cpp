#include "world/ChunkCodec.h"
#include "world/BlockType.h"

#include <algorithm>
#include <utility>

namespace
{
	// Run = [u8 type][u16 length - 1]. Storing length-1 lets one run cover the whole
    // 65536-block chunk (an all-air chunk is 3 bytes) without widening to u32.
    constexpr size_t RUN_SIZE = 3;
    constexpr size_t MAX_RUN = 65536;

    // Table built at compile time; no init-order or thread-safety questions at runtime.    
    constexpr std::array<uint32_t, 256> CRC_TABLE = []
    {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i)
        {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();

    // Writes a 16-bit integer into 2 consecutive bytes in little-endian.
    void Put16(std::vector<uint8_t>& o, uint16_t v) { o.push_back(uint8_t(v)); o.push_back(uint8_t(v >> 8)); }

    // Writes a 32-bit integer into four consecutive bytes in little-endian.
    void Put32(uint8_t* p, uint32_t v)
    { 
        p[0] = uint8_t(v);
        p[1] = uint8_t(v >> 8);
        p[2] = uint8_t(v >> 16);
        p[3] = uint8_t(v >> 24);
    }

    // Gets a 16-bit integer from 2 consecutive bytes in little-endian.
    uint16_t Get16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }

    // Gets a 32-bit integer from 4 consecutive bytes in little-endian.
    uint32_t Get32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }
}

uint32_t ChunkCodec::Crc32(const uint8_t* data, std::size_t size) noexcept
{
    uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i)
        c = CRC_TABLE[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

std::vector<uint8_t> ChunkCodec::Encode(const Blocks& blocks)
{
    std::vector<uint8_t> out;
    out.reserve(4096);                  // typical chunk is ~2.5 KiB: one allocation
    out.resize(HEADER_SIZE, 0);         // header filled in last, once CRC/length are known

    // Array is YXZ, so runs follow Z rows, then X, then Y layers:
    // whole air layers above the terrain collapse into a single run.
    size_t i = 0;
    while (i < blocks.size())
    {
        const BlockType type = blocks[i];
        size_t j = i + 1;
        while (j < blocks.size() && blocks[j] == type && j - i < MAX_RUN)
            ++j;

        out.push_back(std::to_underlying(type));
        Put16(out, static_cast<uint16_t>(j - i - 1));
        i = j;
    }

    /* First 12 bytes contain the header:
    *  Byte 0: Codec
    *  Byte 1-3: Reserved, currently zero
    *  Byte 4-7: CRC32 checksum of payload
    *  Byte 8-11: Payload length in bytes
    *  Byte 12 onwards: Payload */
    const size_t payloadLen = out.size() - HEADER_SIZE;
    out[0] = CODEC_RLE;
    Put32(&out[4], Crc32(out.data() + HEADER_SIZE, payloadLen));
    Put32(&out[8], static_cast<uint32_t>(payloadLen));

    return out;     // RVO
}

std::expected<void, std::string_view> ChunkCodec::Decode(std::span<const uint8_t> blob, Blocks& out)
{
    // Span carries pointer + size together: the two cannot be passed out of step.
    const uint8_t* data = blob.data();
    const std::size_t size = blob.size();

    if (size < HEADER_SIZE)
        return std::unexpected("shorter than header");

    // Reserved bytes must be zero: a future format gets a new codec id instead of
    // silently reusing these, so an old build never misreads a newer blob.
    if (data[0] != CODEC_RLE || data[1] != 0 || data[2] != 0 || data[3] != 0)
        return std::unexpected("unknown codec or reserved bytes set");

    // Check CRC and payload size
    const uint32_t crc = Get32(data + 4);
    const uint32_t payloadLen = Get32(data + 8);
    if (payloadLen != size - HEADER_SIZE || payloadLen % RUN_SIZE != 0)
        return std::unexpected("payload length mismatch");

    const uint8_t* payload = data + HEADER_SIZE;
    if (Crc32(payload, payloadLen) != crc)
        return std::unexpected("CRC mismatch");

    // Pass 1: validate everything without writing. A valid CRC only proves the bytes
    // are what WE wrote - a bug or an old enum layout could still produce a bad id.
    // Two passes instead of a scratch array: a 64 KiB local would blow the 64 KiB
    // default pthread stack on Emscripten.
    constexpr uint8_t TYPE_LIMIT = static_cast<uint8_t>(BlockType::MAX_VALUE);
    size_t total = 0;
    for (size_t p = 0; p < payloadLen; p += RUN_SIZE)
    {
        if (payload[p] >= TYPE_LIMIT)          // would index BlockRegistry out of bounds (UB)
            return std::unexpected("block type out of range");

        total += size_t(Get16(payload + p + 1)) + 1;
        if (total > CHUNK_VOLUME)               // overflow guard before pass 2 writes
            return std::unexpected("runs exceed chunk volume");
    }

    if (total != CHUNK_VOLUME)                  // short chunk = junk tail; reject, don't half-fill
        return std::unexpected("runs short of chunk volume");

    // Pass 2: write, cannot fail now.
    size_t i = 0;
    for (size_t p = 0; p < payloadLen; p += RUN_SIZE)
    {
        const auto type = static_cast<BlockType>(payload[p]);
        const size_t len = size_t(Get16(payload + p + 1)) + 1;
        std::fill_n(out.begin() + i, len, type);
        i += len;
    }

    return {};      // success: an expected<void> holding no error
}