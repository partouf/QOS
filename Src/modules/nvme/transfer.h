#pragma once
// How a request is cut into commands. Pure: tested on the build machine
// (tools/tests/nvme_test.cpp).
#include <cstdint>
#include <span>

namespace nvme::transfer {

constexpr std::uint32_t PAGE = 4096;
constexpr std::uint32_t SECTOR_BITS = 9;	// what the module ata counts in

// One command: whole blocks, of which the wanted sectors start at skipped bytes
struct Piece {
	std::uint64_t block;
	std::uint32_t blocks;
	std::uint32_t skipped;
	std::uint32_t sectors;
};
// The first command for count sectors (not 0) from sector on, at most
// most_bytes (at least a block)
Piece first_piece(std::uint64_t sector, std::uint32_t count, std::uint32_t block_bits, std::uint32_t most_bytes);

// A buffer's place for a command (PRP entries): bytes (not 0) from physical,
// the start of a page, one page after the other in memory
struct Places {
	std::uint64_t first;
	std::uint64_t second;
};
// list: filled if there are more than two pages (at least one entry per page
// after the first); list_physical is its address
Places places_of(std::uint64_t physical, std::uint32_t bytes, std::span<std::uint64_t> list, std::uint64_t list_physical);

} // namespace nvme::transfer
