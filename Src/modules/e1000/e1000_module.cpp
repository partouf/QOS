// The ring 0 module e1000 (interface qos/modules/e1000.h): its cards are
// cards.cpp. This file holds the exports.
#include "cards.h"

#include "qos/modules/e1000.h"
#include "qos/abi/module_api.h"

#include <cstdint>

namespace e1000::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	cards::find();
	return 0;	// no card is fine too: count() is 0
}

} // namespace e1000::detail

std::uint32_t e1000::count()
{
	return cards::count();
}

namespace e1000::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<e1000::count>("count", qos::module_api::MODULES_ONLY),
};

} // namespace e1000::detail

QOS_MODULE("e1000", e1000::detail::EXPORTS, e1000::detail::init);
