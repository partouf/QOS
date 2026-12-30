// The ring 0 module display (interface qos/modules/display.h): the pictures
// are pictures.cpp's. This file holds the exports, init and /dev/fb0.
#include "cards.h"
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

void display::add_card(const std::span<const char> card)
{
	Card added;
	if (card.size() == sizeof(added)) {
		memcpy(&added, card.data(), sizeof(added));
		cards::add(added);
	}
}

void display::add_hdmi_sound(const std::span<const char> sound)
{
	HdmiSound added;
	if (sound.size() == sizeof(added)) {
		memcpy(&added, sound.data(), sizeof(added));
		cards::add_hdmi_sound(added);
	}
}

bool display::show_terminals(const std::uint32_t width, const std::uint32_t height)
{
	return cards::show_terminals(width, height);
}

bool display::use_hdmi_sound()
{
	return cards::use_hdmi_sound();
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
	static_assert(FAILED == fs::FAILED);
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
	qos::module_api::export_function<static_cast<void (*)(std::span<const char>)>(display::add_card)>("add_card", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<void (*)(std::span<const char>)>(display::add_hdmi_sound)>("add_hdmi_sound",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<display::show_terminals>("show_terminals", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<display::use_hdmi_sound>("use_hdmi_sound", qos::module_api::MODULES_ONLY),
};

} // namespace display::detail

QOS_MODULE("display", display::detail::EXPORTS, display::detail::init);
