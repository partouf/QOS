// The ring 0 module display (interface qos/modules/display.h): the pictures
// are pictures.cpp's. This file holds the exports, init and /dev/fb0.
#include "pictures.h"

#include "qos/memory.h"
#include "qos/abi/module_api.h"
#include "qos/modules/channels.h"
#include "qos/modules/display.h"
#include "qos/modules/fs.h"

#include <cstdint>
#include <span>

bool display::info(const std::span<char> out)
{
	channels::PictureSize size;
	if (out.size() != sizeof(Info) || !channels::picture_size(std::span<char>{reinterpret_cast<char *>(&size), sizeof(size)})) {
		return false;
	}
	const Info info{size.width, size.height};
	memcpy(out.data(), &info, sizeof(info));
	return true;
}

std::uint32_t display::write(const std::uint32_t offset, const std::span<const char> pixels)
{
	return pictures::write(offset, pixels);
}

void display::show()
{
	pictures::show();
}

void display::set_vsync(const bool is_on)
{
	pictures::set_vsync(is_on);
}

bool display::vsync()
{
	return pictures::vsync();
}

bool display::timings(const std::span<char> out)
{
	if (out.size() != sizeof(Timings)) {
		return false;
	}
	const auto timings = pictures::timings();
	memcpy(out.data(), &timings, sizeof(timings));
	return true;
}

namespace display::detail {

std::uint32_t write_device(const std::uint32_t offset, const char *data, const std::uint32_t size)
{
	static_assert(FAILED == fs::NO_SIZE);
	return pictures::write(offset, {data, size});
}

std::uint32_t init(const qos::module_api::Environment &)
{
	return pictures::init() && fs::add_device("fb0", reinterpret_cast<std::uintptr_t>(&write_device)) ? 0 : 1;
}

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::span<char>)>(display::info)>("info"),
	qos::module_api::export_function<display::write>("write"),
	qos::module_api::export_function<display::show>("show"),
	qos::module_api::export_function<static_cast<bool (*)(std::span<char>)>(display::timings)>("timings"),
	qos::module_api::export_function<display::set_vsync>("set_vsync"),
	qos::module_api::export_function<display::vsync>("vsync"),
};

} // namespace display::detail

QOS_MODULE("display", display::detail::EXPORTS, display::detail::init);
