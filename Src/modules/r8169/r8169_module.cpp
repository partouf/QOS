// The ring 0 module r8169 (interface qos/modules/r8169.h): its cards are
// cards.cpp. This file holds the exports.
#include "cards.h"

#include "qos/modules/r8169.h"
#include "qos/abi/module_api.h"

#include <cstdint>

namespace r8169::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	cards::find();
	return 0;	// no card is fine too: count() is 0
}

} // namespace r8169::detail

std::uint32_t r8169::count()
{
	return cards::count();
}

namespace r8169::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<r8169::count>("count"),
};

} // namespace r8169::detail

QOS_MODULE("r8169", r8169::detail::EXPORTS, r8169::detail::init);
