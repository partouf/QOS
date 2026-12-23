// Ended programs' sockets and locks let go of (ended_programs.h)
#include "ended_programs.h"

#include "local_sockets/local_sockets.h"
#include "locks.h"

#include "qos/modules/events.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <cstdint>

namespace fs::ended_programs::detail {

std::uint32_t mailbox = events::NONE;	// programs::TOPIC

void on_background(std::uintptr_t)
{
	events::Event event{};
	while (events::receive(mailbox, event)) {
		if (event.kind == programs::ENDED) {
			local_sockets::forget(event.key);
			locks::forget(event.key);
		}
	}
}

} // namespace fs::ended_programs::detail

namespace fs::ended_programs {

bool start()
{
	detail::mailbox = events::new_mailbox();
	return detail::mailbox != events::NONE
		&& events::subscribe(detail::mailbox, events::find_topic(programs::TOPIC), events::ANY) != events::NONE
		&& uptime::in_background(detail::on_background, 0);
}

} // namespace fs::ended_programs
