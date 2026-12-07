// The receive path above the link (see deliver.h)
#include "deliver.h"
#include "ipv4.h"
#include "udp.h"

#include <cstddef>
#include <span>

namespace netstack::deliver {

void ipv4_packet(Ports &ports, Interface &interface, const std::span<const std::byte> bytes)
{
	const auto packet = ipv4::read(bytes);
	if (!packet || !interface.is_addressed_to(packet->destination)) {
		return;
	}
	const auto datagram = udp::read(*packet);
	if (!datagram) {
		return;
	}
	ports.deliver(interface, *datagram);
}

} // namespace netstack::deliver
