// Waiting for a datagram (see receiving.h)
#include "calls/receiving.h"
#include "polling.h"
#include "calls/waiters.h"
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
		const waiters::Object objects[] = {waiters::of(binding)};
		if (!waiters::wait(objects, start, timeout_ms, [&] { return ports.can_take(binding); })) {
			return std::unexpected(ReceiveResult::TIMED_OUT);
		}
	}
}

} // namespace netstack::receiving
