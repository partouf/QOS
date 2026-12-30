#pragma once
// A new ext4 volume: its layout for a number of sectors, and what to write.
// Plain C++ on the module fs's structures and checksums (Src/modules/fs/
// ext4): sbin/mkfs uses it, tools/tests/ext4_format.sh builds it for the
// host (e2fsck checks what it makes).
//
// One kind of volume for every size: blocks of 4KB, groups of 128MB with an
// inode for every 16KB, inodes of 256 bytes, extents, 64-bit numbers,
// checksums, a journal of 4 to 64MB in one piece in group 0. The inode
// tables aren't cleared but in group 0: the groups say that nothing in them
// was used yet, as mke2fs does it.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace mkfs::ext4_format {

constexpr std::uint32_t SECTOR_SIZE = 512;
constexpr std::uint32_t BLOCK_SIZE = 4096;
constexpr std::uint32_t SECTORS_PER_BLOCK = BLOCK_SIZE / SECTOR_SIZE;
constexpr std::uint32_t MOST_LABEL = 16;	// bytes

enum class Refusal : std::uint8_t {
	NONE,
	TOO_SMALL,	// under 16MB
	TOO_BIG,	// more than 2^32 - 1 sectors
};

struct Layout {
	std::uint32_t blocks;
	std::uint32_t groups;
	std::uint32_t descriptor_blocks;
	std::uint32_t journal_blocks;
};
std::optional<Layout> plan(std::uint64_t sectors, Refusal &refusal);

struct Identity {
	std::string_view label;		// at most MOST_LABEL bytes
	std::array<std::uint8_t, 16> uuid;
	std::array<std::uint8_t, 16> hash_seed;
	std::uint32_t now;		// seconds since 1970
};

// Where the volume goes; false: the disk failed
class Output {
public:
	virtual bool write(std::uint64_t block, std::span<const std::byte> blocks) = 0;
	virtual bool clear(std::uint64_t block, std::uint32_t count) = 0;

protected:
	~Output() = default;
};

// Everything the new volume needs. Its first block is cleared first and
// written last: until then nothing takes the partition for a volume.
bool make(const Layout &layout, const Identity &identity, Output &output);

} // namespace mkfs::ext4_format
