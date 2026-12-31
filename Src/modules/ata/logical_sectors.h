#pragma once
// SATA disks whose commands count in sectors of more than 512 bytes ("4K
// native"), read and written in the module's 512-byte ones. Pure: tested
// on the build machine (tools/tests/logical_sectors_test.cpp).
#include <cstdint>
#include <span>

namespace qos::storage::logical_sectors {

constexpr std::uint32_t SECTOR = 512;

// The bytes of a sector as the disk counts, from IDENTIFY DEVICE's words
// 106 and 117-118 (512 if it says nothing about it)
std::uint64_t size_in(std::uint16_t word_106, std::uint16_t word_117, std::uint16_t word_118);
// Whether read and write can do with it: 512 times a power of two, at most most_bytes
bool is_usable(std::uint64_t bytes, std::uint32_t most_bytes);

// The disk's commands: whole blocks (its own sectors), between it and buffer()
class Commands {
public:
	virtual std::span<std::uint8_t> buffer() = 0;	// at least a block
	virtual bool read_blocks(std::uint64_t block, std::uint32_t blocks) = 0;
	virtual bool write_blocks(std::uint64_t block, std::uint32_t blocks) = 0;

protected:
	~Commands() = default;
};

// count sectors from lba on; block_sectors: a block in sectors
bool read(Commands &commands, std::uint32_t block_sectors, std::uint64_t lba, std::uint32_t count, std::uint8_t *out);
// The same; a block written in part is read first
bool write(Commands &commands, std::uint32_t block_sectors, std::uint64_t lba, std::uint32_t count, const std::uint8_t *in);

} // namespace qos::storage::logical_sectors
