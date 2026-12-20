// The stack's work (see polling.h)
#include "polling.h"
#include "link/link.h"
#include "qos/modules/events.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <cstdint>
#include <iterator>

namespace netstack::polling {

void step(Interfaces &interfaces, TcpTable &tcp, EchoReplies &echo_replies, const std::uint32_t programs_mailbox)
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
	echo_replies.flush();
}

} // namespace netstack::polling

namespace netstack::polling::detail {

// Nothing for so long (milliseconds): rests of so many microseconds. 5 ms is
// some 400 frames of the largest size at 1 Gbit/s: they fit a card's ring
struct Rest {
	std::uint32_t quiet_for;
	std::uint32_t microseconds;
};
constexpr Rest RESTS[] = {{1000, 5000}, {20, 1000}, {0, 200}};

constinit std::uint32_t last_traffic = 0;	// uptime::milliseconds; only atomically

} // namespace netstack::polling::detail

namespace netstack::polling {

void note_traffic()
{
	__atomic_store_n(&detail::last_traffic, uptime::milliseconds(), __ATOMIC_RELEASE);
}

std::uint32_t rest_length(const std::uint32_t start)
{
	const auto last_traffic = __atomic_load_n(&detail::last_traffic, __ATOMIC_ACQUIRE);	// before the time: never later
	const auto now = uptime::milliseconds();
	const auto waited = now - start;
	const auto since_traffic = now - last_traffic;
	const auto quiet_for = waited > since_traffic ? waited : since_traffic;
	for (const auto &rest : detail::RESTS) {
		if (quiet_for >= rest.quiet_for) {
			return rest.microseconds;
		}
	}
	return detail::RESTS[std::size(detail::RESTS) - 1].microseconds;
}

void rest(const std::uint32_t start)
{
	uptime::nap(rest_length(start));
}

} // namespace netstack::polling
