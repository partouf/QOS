// The server's screen on QOS (display_screen.h)

#include "display_screen.h"

#include "qos/modules/display.h"

namespace wayland::daemon {

std::optional<DisplayScreen> DisplayScreen::open()
{
	display::Info info;
	if (!display::info(info)) {
		return std::nullopt;
	}
	return DisplayScreen{server::Size{info.width, info.height}};
}

// A row of a window is one run of bytes in the picture: written as it is,
// display copying at most so much per call
void DisplayScreen::put_row(const std::uint32_t x, const std::uint32_t y, const std::span<const server::Pixel> pixels)
{
	auto bytes = std::as_bytes(pixels);
	auto offset = (y * size_.width + x) * static_cast<std::uint32_t>(sizeof(server::Pixel));
	while (!bytes.empty() && is_working_) {
		const auto written = display::write(offset, {reinterpret_cast<const char *>(bytes.data()), bytes.size()});
		if (written == display::FAILED || written == 0) {
			is_working_ = false;
			return;
		}
		bytes = bytes.subspan(written);
		offset += written;
	}
}

void DisplayScreen::present()
{
	display::show();
}

} // namespace wayland::daemon
