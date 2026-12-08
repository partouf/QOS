// The ring 0 module rtl8139 (interface qos/modules/rtl8139.h): its cards are
// cards.cpp. This file holds the exports.
#include "cards.h"

#include "qos/modules/rtl8139.h"
#include "qos/abi/module_api.h"

#include <cstdint>

namespace rtl8139::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	cards::find();
	return 0;	// no card is fine too: count() is 0
}

} // namespace rtl8139::detail

std::uint32_t rtl8139::count()
{
	return cards::count();
}

namespace rtl8139::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<rtl8139::count>("count"),
};

} // namespace rtl8139::detail

QOS_MODULE("rtl8139", rtl8139::detail::EXPORTS, rtl8139::detail::init);
