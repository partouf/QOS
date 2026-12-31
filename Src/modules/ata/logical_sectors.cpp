// Disks with sectors of more than 512 bytes (logical_sectors.h)
#include "logical_sectors.h"

#include <algorithm>
#include <cstring>

namespace qos::storage::logical_sectors {

std::uint64_t size_in(const std::uint16_t word_106, const std::uint16_t word_117, const std::uint16_t word_118)
{
	constexpr std::uint16_t VALID_MASK = 3u << 14;	// bit 15 clear, 14 set: the word means something
	constexpr std::uint16_t VALID = 1u << 14;
	constexpr std::uint16_t IS_LONGER = 1u << 12;	// than 256 words: words 117-118 have the size
	if ((word_106 & VALID_MASK) != VALID || (word_106 & IS_LONGER) == 0) {
		return SECTOR;
	}
	return (word_117 | std::uint64_t{word_118} << 16) * 2;	// in words of 2 bytes
}

bool is_usable(const std::uint64_t bytes, const std::uint32_t most_bytes)
{
	return bytes >= SECTOR && bytes <= most_bytes && (bytes & (bytes - 1)) == 0;
}

bool read(Commands &commands, const std::uint32_t block_sectors, std::uint64_t lba, std::uint32_t count, std::uint8_t *out)
{
	const auto buffer = commands.buffer();
	const auto most_blocks = static_cast<std::uint32_t>(buffer.size() / SECTOR / block_sectors);
	while (count > 0) {
		const auto before = static_cast<std::uint32_t>(lba % block_sectors);
		const auto sectors = std::min(count, most_blocks * block_sectors - before);
		if (!commands.read_blocks(lba / block_sectors, (before + sectors + block_sectors - 1) / block_sectors)) {
			return false;
		}
		std::memcpy(out, buffer.data() + before * SECTOR, sectors * SECTOR);
		out += sectors * SECTOR;
		lba += sectors;
		count -= sectors;
	}
	return true;
}

bool write(Commands &commands, const std::uint32_t block_sectors, std::uint64_t lba, std::uint32_t count, const std::uint8_t *in)
{
	const auto buffer = commands.buffer();
	const auto most_blocks = static_cast<std::uint32_t>(buffer.size() / SECTOR / block_sectors);
	while (count > 0) {
		const auto block = lba / block_sectors;
		const auto before = static_cast<std::uint32_t>(lba % block_sectors);
		const bool is_partial = before != 0 || count < block_sectors;
		const auto blocks = is_partial ? 1 : std::min(count / block_sectors, most_blocks);
		const auto sectors = is_partial ? std::min(count, block_sectors - before) : blocks * block_sectors;
		if (is_partial && !commands.read_blocks(block, 1)) {
			return false;
		}
		std::memcpy(buffer.data() + before * SECTOR, in, sectors * SECTOR);
		if (!commands.write_blocks(block, blocks)) {
			return false;
		}
		in += sectors * SECTOR;
		lba += sectors;
		count -= sectors;
	}
	return true;
}

} // namespace qos::storage::logical_sectors
