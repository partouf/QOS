#pragma once

// For user programs (Src/user/): events (qos/modules/events.h) through
// system calls.

#include "qos/modules/events.h"
#include "qos/runtime/system_call.h"

#include <cstdint>
#include <string_view>

namespace qos::runtime {

// Events (qos/modules/events.h), on the program's own mailbox; see
// EVENT_* in qos/abi/syscall.h. Ids are syscall::ERROR (= events::NONE) when
// refused.
//
//   const auto topic = qos::runtime::create_topic("mine"sv);
//   qos::runtime::subscribe(topic, events::ANY);
//   qos::runtime::publish(events::Event{topic, KIND, key, 0, {value, 0}});	// the kernel sets the sequence
//   events::Event event;
//   while (qos::runtime::receive(event)) { ... }

// A new topic owned by this program (it goes when the program ends);
// flags: 0 or events::MERGE
inline std::uint32_t create_topic(const std::string_view name, const std::uint32_t flags = 0)
{
	return system_call(syscall::EVENT_CREATE, reinterpret_cast<std::uintptr_t>(name.data()), name.size(), flags);
}

// An existing topic, unless it is for modules only
inline std::uint32_t find_topic(const std::string_view name)
{
	return system_call(syscall::EVENT_FIND, reinterpret_cast<std::uintptr_t>(name.data()), name.size());
}

// Subscribe the program's mailbox to topic's events with key (events::ANY: all)
inline std::uint32_t subscribe(const std::uint32_t topic, const std::uint32_t key)
{
	return system_call(syscall::EVENT_SUBSCRIBE, topic, key);
}

// Only the program's own subscriptions
inline bool unsubscribe(const std::uint32_t subscription)
{
	return system_call(syscall::EVENT_UNSUBSCRIBE, subscription) == 0;
}

// Only on the program's own topics
inline bool publish(const events::Event &event)
{
	return system_call(syscall::EVENT_PUBLISH, reinterpret_cast<std::uintptr_t>(&event)) == 0;
}

// The oldest event in the program's mailbox; false if there is none
inline bool receive(events::Event &event)
{
	return system_call(syscall::EVENT_RECEIVE, reinterpret_cast<std::uintptr_t>(&event)) == 0;
}

// Sleep until an event waits in the program's mailbox (true) or timeout
// timer ticks (100 per second; 0: no timeout) went by (false). Subscribe
// first: without a mailbox it returns false at once.
inline bool wait_event(const std::uint32_t timeout = 0)
{
	return system_call(syscall::EVENT_WAIT, timeout) == 0;
}

} // namespace qos::runtime
