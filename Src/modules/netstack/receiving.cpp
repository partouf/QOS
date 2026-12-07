// Waiting for a datagram (see receiving.h)
#include "receiving.h"
#include "link.h"
#include "qos/modules/uptime.h"

#include <cstdint>
#include <expected>
#include <utility>

namespace netstack::receiving {

std::expected<ReceivedDatagram, ReceiveResult> wait_for_datagram(Ports &ports, const Binding binding,
	const std::uint32_t timeout_ms)
{
	const auto bound = ports.find(binding);
	if (!bound) {
		return std::unexpected(ReceiveResult::BAD_ARGUMENTS);
	}
	const auto start = uptime::milliseconds();
	for (;;) {
		if (auto datagram = ports.take(binding)) {
			return std::move(*datagram);
		}
		if (link::poll(*bound->interface)) {
			continue;	// what the card holds first, also with a timeout of 0
		}
		if (uptime::milliseconds() - start >= timeout_ms) {
			return std::unexpected(ReceiveResult::TIMED_OUT);
		}
		asm volatile("pause");	// nothing arrived: the program has its processor to itself
	}
}

} // namespace netstack::receiving
