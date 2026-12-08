// The sockets of programs that ended (ended.h)
#include "ended.h"

#include "datagrams.h"
#include "tcp.h"

#include "qos/modules/events.h"
#include "qos/modules/programs.h"

#include <cstdint>

namespace netsockets::ended::detail {

std::uint32_t mailbox = events::NONE;	// programs::TOPIC

} // namespace netsockets::ended::detail

namespace netsockets::ended {

bool start()
{
	detail::mailbox = events::new_mailbox();
	return detail::mailbox != events::NONE
		&& events::subscribe(detail::mailbox, events::find_topic(programs::TOPIC), events::ANY) != events::NONE;
}

void close_sockets()
{
	events::Event event{};
	while (events::receive(detail::mailbox, event)) {
		if (event.kind == programs::ENDED) {
			datagrams::close_all(event.key);
			tcp::close_all(event.key);
		}
	}
}

} // namespace netsockets::ended
