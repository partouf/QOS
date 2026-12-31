// Requests as commands (transfer.h)
#include "transfer.h"

#include <algorithm>

namespace nvme::transfer {

Piece first_piece(const std::uint64_t sector, const std::uint32_t count, const std::uint32_t block_bits,
	const std::uint32_t most_bytes)
{
	const std::uint32_t sectors_per_block = 1u << (block_bits - SECTOR_BITS);
	const auto before = static_cast<std::uint32_t>(sector % sectors_per_block);
	const std::uint32_t most_sectors = (most_bytes >> block_bits) * sectors_per_block - before;
	const auto sectors = std::min(count, most_sectors);
	return {.block = sector / sectors_per_block,
		.blocks = (before + sectors + sectors_per_block - 1) / sectors_per_block,
		.skipped = before << SECTOR_BITS,
		.sectors = sectors};
}

Places places_of(const std::uint64_t physical, const std::uint32_t bytes, const std::span<std::uint64_t> list,
	const std::uint64_t list_physical)
{
	const std::uint32_t pages = (bytes + PAGE - 1) / PAGE;
	if (pages <= 2) {
		return {.first = physical, .second = pages == 2 ? physical + PAGE : 0};
	}
	for (std::uint32_t page = 1; page < pages; ++page) {
		list[page - 1] = physical + std::uint64_t{page} * PAGE;
	}
	return {.first = physical, .second = list_physical};
}

} // namespace nvme::transfer
