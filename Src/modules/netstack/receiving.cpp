// Waiting for a datagram (see receiving.h)
#include "receiving.h"
#include "qos/modules/uptime.h"

#include <cstdint>
#include <expected>
#include <utility>

namespace netstack::receiving {

std::expected<ReceivedDatagram, ReceiveResult> wait_for_datagram(Ports &ports, void (*const step)(),
	const Binding binding, const std::uint32_t timeout_ms)
{
	if (!ports.find(binding)) {
		return std::unexpected(ReceiveResult::BAD_ARGUMENTS);
	}
	const auto start = uptime::milliseconds();
	for (;;) {
		step();	// what the cards hold first, also with a timeout of 0
		if (auto datagram = ports.take(binding)) {
			return std::move(*datagram);
		}
		if (uptime::milliseconds() - start >= timeout_ms) {
			return std::unexpected(ReceiveResult::TIMED_OUT);
		}
		asm volatile("pause");	// nothing arrived: the program has its processor to itself
	}
}

} // namespace netstack::receiving
