// The ring 0 module bochsvga (interface qos/modules/bochsvga.h): the card is
// card.cpp's; this file holds the exports and init.
#include "card.h"

#include "qos/spinlock.h"
#include "qos/abi/module_api.h"
#include "qos/modules/bochsvga.h"
#include "qos/modules/channels.h"
#include "qos/modules/display.h"
#include "qos/modules/programs.h"

#include <cstdint>

namespace bochsvga::detail {

constinit qos::SpinLock lock;	// one switch at a time
bool is_on;

bool never_flipping() { return false; }	// card::flip shows it at once

Result text_on(const std::uint32_t width, const std::uint32_t height)
{
	const qos::SpinLock::Hold hold{lock};
	if (!card::is_found()) {
		return Result::NO_CARD;
	}
	if (is_on) {
		return Result::NO_PICTURE;
	}
	const auto shown = card::show(width, height);
	if (shown.pixels == 0) {
		return Result::NO_MODE;
	}
	if (!channels::use_picture(channels::Picture{
			.pixels = shown.pixels,
			.width = width,
			.height = height,
			.pitch = shown.pitch,
			.hidden = shown.hidden,
			.flip = &card::flip,
			.is_flipping = &never_flipping,
			.leave = &card::show_text,
		})) {
		card::show_text();
		return Result::NO_PICTURE;
	}
	is_on = true;
	return Result::DONE;
}

std::uint32_t init(const qos::module_api::Environment &)
{
	if (card::find()) {	// none is fine too
		display::add_card({[](const std::uint32_t width, const std::uint32_t height) { return text_on(width, height) == Result::DONE; }, nullptr});
	}
	return 0;
}

} // namespace bochsvga::detail

std::uint32_t bochsvga::text_on(const std::uint32_t width, const std::uint32_t height)
{
	return static_cast<std::uint32_t>(detail::text_on(width, height));
}

std::uint32_t bochsvga::text_off()
{
	const qos::SpinLock::Hold hold{detail::lock};
	if (!detail::is_on) {
		return static_cast<std::uint32_t>(Result::NO_PICTURE);
	}
	card::show_text();	// first: the text is drawn into the VGA's memory
	channels::use_text();
	detail::is_on = false;
	return static_cast<std::uint32_t>(Result::DONE);
}

namespace bochsvga::detail {

constexpr std::uint32_t DAEMONS_AND_UP = qos::module_api::up_to_clearance(programs::CLEARANCE_DAEMONS);

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<bochsvga::text_on>("text_on", DAEMONS_AND_UP),
	qos::module_api::export_function<bochsvga::text_off>("text_off", DAEMONS_AND_UP),
};

} // namespace bochsvga::detail

QOS_MODULE("bochsvga", bochsvga::detail::EXPORTS, bochsvga::detail::init);
