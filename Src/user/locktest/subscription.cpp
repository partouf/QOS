// locktest's events (C++: the runtime's Topic and Mailbox): a topic of the
// copy's own, the original subscribed to it while it waits for a lock
#include "qos/runtime/events.h"

#include <cstdint>
#include <string_view>

namespace qos::locktest::detail {

constexpr std::string_view TOPIC = "locktest";

qos::runtime::Topic made;
qos::runtime::Topic subscribed;

} // namespace qos::locktest::detail

extern "C" int locktest_make_topic(void)
{
	qos::locktest::detail::made = qos::runtime::Topic::create(qos::locktest::detail::TOPIC);
	return static_cast<bool>(qos::locktest::detail::made);
}

extern "C" int locktest_publish(const unsigned kind)
{
	return qos::locktest::detail::made.publish(kind, 1);
}

extern "C" int locktest_subscribe(void)
{
	qos::locktest::detail::subscribed = qos::runtime::Topic::find(qos::locktest::detail::TOPIC);
	return qos::locktest::detail::subscribed && qos::locktest::detail::subscribed.subscribe();
}

// Whether an event of kind from the topic waits in the mailbox
extern "C" int locktest_received(const unsigned kind)
{
	events::Event event{};
	while (qos::runtime::Mailbox::receive(event)) {
		if (event.topic == qos::locktest::detail::subscribed.id() && event.kind == kind) {
			return 1;
		}
	}
	return 0;
}
