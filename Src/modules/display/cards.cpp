// The cards drivers told of (see cards.h)
#include "cards.h"

#include "qos/spinlock.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace display::cards::detail {

constinit qos::SpinLock lock;	// what follows
std::vector<Card> *known;
std::optional<HdmiSound> sound;

// A copy: a card is asked without the lock
std::vector<Card> all()
{
	const qos::SpinLock::Hold hold{lock};
	return known != nullptr ? *known : std::vector<Card>{};
}

} // namespace display::cards::detail

namespace display::cards {

void add(const Card &card)
{
	const qos::SpinLock::Hold hold{detail::lock};
	if (detail::known == nullptr) {
		detail::known = new std::vector<Card>;
	}
	detail::known->push_back(card);
}

void add_hdmi_sound(const HdmiSound &sound)
{
	const qos::SpinLock::Hold hold{detail::lock};
	detail::sound = sound;
}

bool show_terminals(const std::uint32_t width, const std::uint32_t height)
{
	return std::ranges::any_of(detail::all(), [=](const Card &card) { return card.show_terminals(width, height); });
}

bool use_hdmi_sound()
{
	std::optional<HdmiSound> sound;
	{
		const qos::SpinLock::Hold hold{detail::lock};
		sound = detail::sound;
	}
	if (!sound || !sound->is_there()
		|| std::ranges::none_of(detail::all(), [](const Card &card) { return card.send_sound != nullptr && card.send_sound(); })) {
		return false;	// the jacks stay it
	}
	sound->use();
	return true;
}

} // namespace display::cards
