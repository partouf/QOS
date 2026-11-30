#pragma once

// The interface of the event system (QKernel, Src/cpp/kernel/events.cpp,
// kernel side qos/events.h): messages, not callbacks. Plain C++: it needs
// nothing from QOS.
//
// A publisher creates a topic ("fs.files") and publishes events on it.
// Whoever wants them subscribes a mailbox (a queue of its own) to the
// topic, optionally for one key only, and takes them out with receive()
// when it likes; nothing of the subscriber runs when an event is
// published.
//
// An event is a notification, not data: it says what changed (topic, key,
// kind, a range first/count whose meaning belongs to the topic) and the
// reader reads the state itself. Identical events still waiting in a
// mailbox are merged. A full mailbox drops events and then gives one LOST:
// check everything again. When a topic goes (a program that created it
// ends), its subscribers get CLOSED, and nothing more comes from it.
//
// Guideline for publishers: publish after the action, once the change is
// visible to readers (for a disk write: in the cache, not necessarily on
// the medium). Nothing checks this.
//
// Only a topic's owner publishes on it if the owner is a program; a topic
// can be for modules only (programs can't subscribe to it).

#include <cstdint>

namespace events {

struct Event {
	std::uint32_t topic;	// the topic's Id
	std::uint32_t key;	// what in the topic, e.g. a disk or a file
	std::uint32_t kind;	// what happened; the topic defines its kinds
	std::uint32_t first;	// a range, if the topic uses one
	std::uint32_t count;

	friend constexpr bool operator==(const Event &, const Event &) = default;
};
static_assert(sizeof(Event) == 20);

constexpr std::uint32_t ANY = 0xFFFFFFFF;	// subscribe: every key

// Kinds from KIND_RESERVED on belong to the event system itself
constexpr std::uint32_t KIND_RESERVED = 0xFFFFFF00;
constexpr std::uint32_t LOST = 0xFFFFFFFF;	// events were dropped (topic, key: ANY)
constexpr std::uint32_t CLOSED = 0xFFFFFFFE;	// the topic is gone (key: ANY)

} // namespace events
