// The ring 0 module bce (interface qos/modules/bce.h): its ports are
// cards.cpp. This file holds the exports.
#include "cards.h"

#include "qos/modules/bce.h"
#include "qos/abi/module_api.h"

#include <cstdint>

namespace bce::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	cards::find();
	return 0;	// no card is fine too: count() is 0
}

} // namespace bce::detail

std::uint32_t bce::count()
{
	return cards::count();
}

namespace bce::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<bce::count>("count", qos::module_api::MODULES_ONLY),
};

} // namespace bce::detail

QOS_MODULE("bce", bce::detail::EXPORTS, bce::detail::init);
