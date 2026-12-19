#pragma once

// The server's screen on QOS: the daemon's picture of the module display
// (Docs/Wayland.md, "The framebuffer as it is"), on its own terminal.

#include "seams.h"

#include <cstdint>
#include <optional>
#include <span>

namespace wayland::daemon {

class DisplayScreen final : public server::Screen {
public:
	// nullopt if programs can't show pictures now (VGA text)
	static std::optional<DisplayScreen> open();

	server::Size size() const override { return size_; }
	std::uint32_t refresh_millihertz() const override { return 0; }	// display doesn't know it
	void put_row(std::uint32_t x, std::uint32_t y, std::span<const server::Pixel> pixels) override;
	void present() override;

	// false once display refused a write (no terminal, or another
	// program's picture on it)
	bool is_working() const { return is_working_; }

private:
	explicit DisplayScreen(server::Size size) : size_{size} {}

	server::Size size_;
	bool is_working_ = true;
};

} // namespace wayland::daemon
