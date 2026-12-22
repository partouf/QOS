// The free space of a disk (free_space.h)
#include "free_space.h"

#include <algorithm>

namespace fdisk::free_space {

std::vector<Range> gaps(const Range area, std::vector<Range> taken)
{
	std::ranges::sort(taken, {}, &Range::first);
	std::vector<Range> result;
	auto at = area.first;
	for (const auto &range : taken) {
		const auto until = std::min(range.first, area.end());
		if (until > at) {
			result.push_back(Range{at, until - at});
		}
		at = std::max(at, range.end());
	}
	if (area.end() > at) {
		result.push_back(Range{at, area.end() - at});
	}
	return result;
}

std::optional<Range> first_fit(const std::vector<Range> &gaps, const std::uint64_t sectors)
{
	for (const auto &gap : gaps) {
		const auto start = (gap.first + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
		if (start >= gap.end()) {
			continue;
		}
		const auto room = gap.end() - start;
		if (sectors == 0) {
			return Range{start, room};
		}
		if (sectors <= room) {
			return Range{start, sectors};
		}
	}
	return std::nullopt;
}

} // namespace fdisk::free_space
