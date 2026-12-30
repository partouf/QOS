// The ring 0 module radeon (interface qos/modules/radeon.h): the cards are
// cards.cpp's, their memory video_memory.cpp's, their
// copy engine copy_engine.cpp's, what tries it engine_tests.cpp's,
// pictures screen.cpp's. This file holds the exports
// and init.
#include "cards.h"
#include "copy_engine.h"
#include "engine_tests.h"
#include "hdmi.h"
#include "screen.h"
#include "video_memory.h"

#include "qos/memory.h"
#include "qos/abi/module_api.h"
#include "qos/modules/display.h"
#include "qos/modules/programs.h"
#include "qos/modules/radeon.h"

#include <cstdint>
#include <span>

bool radeon::card(const std::uint32_t index, const std::span<char> out)
{
	const auto *found = cards::get(index);
	if (found == nullptr || out.size() != sizeof(Card)) {
		return false;
	}
	memcpy(out.data(), &found->card, sizeof(Card));
	return true;
}

std::uint32_t radeon::test_memory(const std::uint32_t index)
{
	const auto *found = cards::get(index);
	return static_cast<std::uint32_t>(found != nullptr ? video_memory::test(*found) : Result::NO_CARD);
}

std::uint32_t radeon::test_engine(const std::uint32_t index)
{
	const auto *found = cards::get(index);
	return static_cast<std::uint32_t>(found != nullptr ? engine_tests::write_a_word(*found) : Result::NO_CARD);
}

std::uint32_t radeon::test_copy(const std::uint32_t index)
{
	const auto *found = cards::get(index);
	return static_cast<std::uint32_t>(found != nullptr ? engine_tests::fill_and_copy(*found) : Result::NO_CARD);
}

std::uint32_t radeon::measure(const std::uint32_t index, const std::span<char> out)
{
	const auto *found = cards::get(index);
	Speeds speeds;
	if (found == nullptr || out.size() != sizeof(speeds)) {
		return static_cast<std::uint32_t>(Result::NO_CARD);
	}
	if (screen::is_on()) {
		return static_cast<std::uint32_t>(Result::BUSY);	// it would draw over the pictures
	}
	const auto result = engine_tests::measure(*found, speeds);
	memcpy(out.data(), &speeds, sizeof(speeds));
	return static_cast<std::uint32_t>(result);
}

namespace radeon::detail {

// do_it(card)'s Result as exports give it, NO_CARD without a card
template <typename DoIt>
std::uint32_t with_card(const std::uint32_t index, const DoIt do_it)
{
	const auto *found = cards::get(index);
	return static_cast<std::uint32_t>(found != nullptr ? do_it(*found) : Result::NO_CARD);
}

} // namespace radeon::detail

std::uint32_t radeon::screen_on(const std::uint32_t index, const std::span<char> out)
{
	return detail::with_card(index, [out](const cards::Found &card) {
		Screen screen{};
		if (out.size() != sizeof(screen)) {
			return Result::OUTSIDE;
		}
		const auto result = screen::on(card, screen);
		memcpy(out.data(), &screen, sizeof(screen));
		return result;
	});
}

std::uint32_t radeon::screen_off(const std::uint32_t index)
{
	return detail::with_card(index, screen::off);
}

std::uint32_t radeon::fill(const std::uint32_t index, const std::uint32_t x, const std::uint32_t y, const std::uint32_t width,
	const std::uint32_t height, const std::uint32_t colour)
{
	return detail::with_card(index,
		[&](const cards::Found &card) { return screen::fill(card, {x, y, width, height}, colour); });
}

std::uint32_t radeon::copy(const std::uint32_t index, const std::uint32_t x, const std::uint32_t y, const std::uint32_t width,
	const std::uint32_t height, const std::uint32_t to_x, const std::uint32_t to_y)
{
	return detail::with_card(index,
		[&](const cards::Found &card) { return screen::copy(card, {x, y, width, height}, to_x, to_y); });
}

std::uint32_t radeon::put(const std::uint32_t index, const std::uint32_t x, const std::uint32_t y, const std::uint32_t width,
	const std::span<const char> pixels)
{
	return detail::with_card(index, [&](const cards::Found &card) { return screen::put(card, x, y, width, pixels); });
}

std::uint32_t radeon::flip(const std::uint32_t index)
{
	return detail::with_card(index, screen::flip);
}

std::uint32_t radeon::text_on(const std::uint32_t index)
{
	return detail::with_card(index, screen::text_on);
}

std::uint32_t radeon::text_off(const std::uint32_t index)
{
	return detail::with_card(index, screen::text_off);
}

std::uint32_t radeon::sound_on(const std::uint32_t index)
{
	return detail::with_card(index, hdmi::sound_on);
}

std::uint32_t radeon::sound_off(const std::uint32_t index)
{
	return detail::with_card(index, hdmi::sound_off);
}

bool radeon::engine(const std::uint32_t index, const std::span<char> out)
{
	const auto *found = cards::get(index);
	if (found == nullptr || out.size() != sizeof(Engine)) {
		return false;
	}
	const auto state = copy_engine::state(*found);
	memcpy(out.data(), &state, sizeof(state));
	return true;
}

namespace radeon::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	cards::find_all();	// none is fine too
	if (cards::get(0) != nullptr) {
		constexpr auto DONE = static_cast<std::uint32_t>(Result::DONE);
		display::add_card({[](std::uint32_t, std::uint32_t) { return radeon::text_on(0) == DONE; },
			[] { return radeon::sound_on(0) == DONE; }});
	}
	return 0;
}

constexpr std::uint32_t DAEMONS_AND_UP = qos::module_api::up_to_clearance(programs::CLEARANCE_DAEMONS);

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(radeon::card)>("card"),
	qos::module_api::export_function<radeon::test_memory>("test_memory", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::test_engine>("test_engine", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::test_copy>("test_copy", DAEMONS_AND_UP),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<char>)>(radeon::measure)>(
		"measure", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::screen_on>("screen_on", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::screen_off>("screen_off", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::fill>("fill", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::copy>("copy", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::put>("put", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::flip>("flip", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::text_on>("text_on", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::text_off>("text_off", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::sound_on>("sound_on", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::sound_off>("sound_off", DAEMONS_AND_UP),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(radeon::engine)>("engine"),
};

} // namespace radeon::detail

QOS_MODULE("radeon", radeon::detail::EXPORTS, radeon::detail::init);
