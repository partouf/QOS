// Routing (see routing.h)
#include "ip/routing.h"

#include <expected>
#include <optional>

namespace netstack::routing {

std::expected<Route, SendResult> route(Interfaces &interfaces, const ipv4::Address destination,
	const std::optional<ipv4::Address> bound_source)
{
	if (bound_source) {
		auto *interface = interfaces.owner_of(*bound_source);
		if (interface == nullptr) {
			return std::unexpected(SendResult::NO_INTERFACE);
		}
		const auto next_hop = interface->next_hop(destination);
		if (!next_hop) {
			return std::unexpected(SendResult::NO_ROUTE);
		}
		return Route{interface, *bound_source, *next_hop};
	}
	const auto present = interfaces.present();
	if (present.count == 0) {
		return std::unexpected(SendResult::NO_INTERFACE);
	}
	for (std::uint32_t i = 0; i < present.count; ++i) {
		auto *interface = present.interfaces[i];
		if (interface->is_on_link(destination)) {
			if (const auto source = interface->source_for(destination)) {
				return Route{interface, *source, destination};
			}
		}
	}
	for (std::uint32_t i = 0; i < present.count; ++i) {
		auto *interface = present.interfaces[i];
		if (const auto gateway = interface->next_hop(destination)) {
			if (const auto source = interface->source_for(*gateway)) {
				return Route{interface, *source, *gateway};
			}
		}
	}
	return std::unexpected(SendResult::NO_ROUTE);
}

} // namespace netstack::routing
