// The ring 0 module radeon (interface qos/modules/radeon.h): the cards are
// cards.cpp's, their memory video_memory.cpp's. This file holds the exports
// and init.
#include "cards.h"
#include "video_memory.h"

#include "qos/memory.h"
#include "qos/abi/module_api.h"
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

namespace radeon::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	cards::find_all();	// none is fine too
	return 0;
}

constexpr std::uint32_t DAEMONS_AND_UP = qos::module_api::up_to_group(programs::GROUP_DAEMONS);

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(radeon::card)>("card"),
	qos::module_api::export_function<radeon::test_memory>("test_memory", DAEMONS_AND_UP),
};

} // namespace radeon::detail

QOS_MODULE("radeon", radeon::detail::EXPORTS, radeon::detail::init);
