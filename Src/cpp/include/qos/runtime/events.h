#pragma once

// For user programs (Src/user/): events (qos/modules/events.h) through
// system calls (EVENT_* in qos/abi/syscall.h). A Topic is one topic, by
// its Id: made or found by name, published on, subscribed to; it ends its
// subscription when it goes (so it can be moved, not copied). Events
// arrive in the program's one mailbox, which Mailbox reads.
//
//   auto keys = qos::runtime::Topic::find(keyboard::TOPIC);
//   if (!keys || !keys.subscribe()) { ...no keyboard... }
//   events::Event event;
//   while (qos::runtime::Mailbox::wait() && qos::runtime::Mailbox::receive(event)) { ... }
//
//   const auto mine = qos::runtime::Topic::create("mine"sv);
//   mine.publish(KIND, key, value);	// the kernel sets the sequence

#include "qos/modules/events.h"

#include <cstdint>
#include <string_view>

namespace qos::runtime {

class Topic {
public:
	constexpr Topic() = default;	// none
	constexpr explicit Topic(const std::uint32_t id) : id_{id} {}
	Topic(Topic &&other) noexcept;
	Topic &operator=(Topic &&other) noexcept;
	Topic(const Topic &) = delete;
	Topic &operator=(const Topic &) = delete;
	~Topic();	// unsubscribes

	// A new topic owned by this program (it goes when the program ends);
	// flags: 0 or events::MERGE. None if refused (the name is taken, empty
	// or too long, other flags).
	static Topic create(std::string_view name, std::uint32_t flags = 0);

	// An existing topic; none if there is no such topic or it is for
	// modules only
	static Topic find(std::string_view name);

	constexpr std::uint32_t id() const { return id_; }
	constexpr explicit operator bool() const { return id_ != events::NONE; }	// syscall::ERROR is events::NONE
	friend constexpr bool operator==(const Topic &a, const Topic &b) { return a.id_ == b.id_; }

	// Subscribe the program's mailbox to this topic's events with key
	// (events::ANY: all), instead of the subscription it had; false if
	// refused. Ends with unsubscribe() or when the Topic goes. (Another key
	// as well: another Topic of the same topic.)
	bool subscribe(std::uint32_t key = events::ANY);
	bool unsubscribe();	// false if it wasn't subscribed or the kernel refuses
	constexpr bool is_subscribed() const { return subscription_ != events::NONE; }
	constexpr std::uint32_t subscription() const { return subscription_; }	// its Id, events::NONE

	// Publish an event on this topic (only on the program's own topics, and
	// not with the system's kinds, from events::KIND_RESERVED on)
	bool publish(std::uint32_t kind, std::uint32_t key, std::uint64_t data0 = 0, std::uint64_t data1 = 0) const;

private:
	std::uint32_t id_ = events::NONE;
	std::uint32_t subscription_ = events::NONE;
};

// The program's mailbox (one per program, made by the kernel at its first
// subscription), where the events of its subscriptions arrive in order
class Mailbox {
public:
	Mailbox() = delete;

	// The oldest event; false if there is none
	static bool receive(events::Event &event);

	// Sleep until an event waits (true) or timeout timer ticks (100 per
	// second; 0: no timeout) went by (false). Subscribe first: without a
	// mailbox it returns false at once.
	static bool wait(std::uint32_t timeout = 0);
};

} // namespace qos::runtime
