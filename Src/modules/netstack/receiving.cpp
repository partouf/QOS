// Waiting for a datagram (see receiving.h)
#include "receiving.h"
#include "polling.h"
#include "qos/modules/uptime.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace netstack::receiving {

std::expected<TakenDatagram, ReceiveResult> wait_for_datagram(Ports &ports, void (*const step)(),
	const Binding binding, const std::span<std::byte> out, const std::uint32_t timeout_ms)
{
	if (!ports.find(binding)) {
		return std::unexpected(ReceiveResult::BAD_ARGUMENTS);
	}
	const auto start = uptime::milliseconds();
	for (;;) {
		step();	// what the cards hold first, also with a timeout of 0
		if (const auto datagram = ports.take(binding, out)) {
			return *datagram;
		}
		if (uptime::milliseconds() - start >= timeout_ms) {
			return std::unexpected(ReceiveResult::TIMED_OUT);
		}
		polling::rest(start);	// nothing arrived
	}
}

} // namespace netstack::receiving
