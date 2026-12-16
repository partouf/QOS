// The ring 0 module radeon (interface qos/modules/radeon.h): the cards are
// cards.cpp's, their memory video_memory.cpp's, their
// copy engine copy_engine.cpp's, what tries it engine_tests.cpp's. This file holds the exports
// and init.
#include "cards.h"
#include "copy_engine.h"
#include "engine_tests.h"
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
	const auto result = engine_tests::measure(*found, speeds);
	memcpy(out.data(), &speeds, sizeof(speeds));
	return static_cast<std::uint32_t>(result);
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
	return 0;
}

constexpr std::uint32_t DAEMONS_AND_UP = qos::module_api::up_to_group(programs::GROUP_DAEMONS);

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(radeon::card)>("card"),
	qos::module_api::export_function<radeon::test_memory>("test_memory", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::test_engine>("test_engine", DAEMONS_AND_UP),
	qos::module_api::export_function<radeon::test_copy>("test_copy", DAEMONS_AND_UP),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<char>)>(radeon::measure)>(
		"measure", DAEMONS_AND_UP),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(radeon::engine)>("engine"),
};

} // namespace radeon::detail

QOS_MODULE("radeon", radeon::detail::EXPORTS, radeon::detail::init);
