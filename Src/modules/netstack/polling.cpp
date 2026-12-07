// The stack's work (see polling.h)
#include "polling.h"
#include "link.h"
#include "qos/modules/events.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <cstdint>

namespace netstack::polling {

void step(Interfaces &interfaces, TcpTable &tcp, const std::uint32_t programs_mailbox)
{
	if (programs_mailbox != events::NONE) {
		events::Event event{};
		while (events::receive(programs_mailbox, event)) {
			if (event.kind == programs::ENDED) {
				tcp.abort_owned_by(event.key, uptime::milliseconds());
			}
		}
	}
	const auto present = interfaces.present();
	for (std::uint32_t i = 0; i < present.count; ++i) {
		link::drain(*present.interfaces[i]);
	}
	const auto now = uptime::milliseconds();
	tcp.run_timers(now);	// before the flush: what they make goes out now
	tcp.flush(now);
}

} // namespace netstack::polling

namespace netstack::polling {

void rest()
{
	uptime::nap(REST_MICROSECONDS);
}

} // namespace netstack::polling
