#pragma once
// The free space of a disk for fdisk: the gaps between what is taken (the
// partitions, the root's file system) within the area a table leaves for
// partitions, and where a new partition fits ("add free")
#include <cstdint>
#include <optional>
#include <vector>

namespace fdisk::free_space {

constexpr std::uint64_t ALIGNMENT = 2048;	// 1MB: new partitions start there

struct Range {
	std::uint64_t first;
	std::uint64_t sectors;
	std::uint64_t end() const { return first + sectors; }
};

// The gaps of area that none of taken (in any order) covers
std::vector<Range> gaps(Range area, std::vector<Range> taken);

// The first gap with room for sectors from an aligned start, as the range
// it would take; sectors 0: the rest of the first gap with an aligned
// start in it. nullopt if none has room.
std::optional<Range> first_fit(const std::vector<Range> &gaps, std::uint64_t sectors);

} // namespace fdisk::free_space
