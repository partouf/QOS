// Where windows go (placement.h)

#include "placement.h"

namespace wayland::server::placement {

std::vector<Rect> side_by_side(const Size screen, const std::size_t count)
{
	std::vector<Rect> places;
	if (count == 0) {
		return places;
	}
	const auto width = screen.width / static_cast<std::uint32_t>(count);
	for (std::size_t i = 0; i < count; ++i) {
		const auto x = static_cast<std::uint32_t>(i) * width;
		const bool is_last = i + 1 == count;
		places.push_back(Rect{.x = x, .y = 0, .width = is_last ? screen.width - x : width, .height = screen.height});
	}
	return places;
}

} // namespace wayland::server::placement
