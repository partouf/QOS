#pragma once

// The interface of the event system (QKernel, Src/cpp/kernel/events.cpp,
// kernel side qos/kernel/events.h): messages, not callbacks. Plain C++: it needs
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
// reader reads the state itself. An event identical to the newest one
// waiting in the mailbox is merged with it; events never change order (A,
// B, A arrives as A, B, A). A full mailbox drops events and then gives one LOST:
// check everything again. When a topic goes (a program that created it
// ends), its subscribers get CLOSED, and nothing more comes from it.
//
// Guideline for publishers: publish after the action, once the change is
// visible to readers (for a disk write: in the cache, not necessarily on
// the medium). Nothing checks this.
//
// Only a topic's owner publishes on it if the owner is a program; a topic
// can be for modules only (programs can't subscribe to it).
//
// Modules: the functions below are exports of QKernel itself, which
// registers them as the module "events" before it loads any module; a
// module links against Output/libevents.so and calls them directly. All
// are for modules only (programs get system calls of their own). Ring 0 is
// trusted: a module may publish on any topic and use any mailbox Id.
//
//   // in init(): before any program runs, so no program can take the name
//   topic = events::create_topic("ata.sectors", events::MODULES_ONLY);
//   // a subscriber, e.g. in its init()
//   mailbox = events::new_mailbox();
//   events::subscribe(mailbox, topic, events::ANY);
//   // publisher, after the action
//   events::publish(topic, disk, ata::SECTORS_WRITTEN, lba, count);
//   // subscriber, whenever it is called
//   events::Event event;
//   while (events::receive(mailbox, event)) { ... }

#include <cstdint>
#include <span>
#include <string_view>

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

constexpr std::uint32_t NONE = 0xFFFFFFFF;	// no such topic / mailbox / subscription
constexpr std::uint32_t ANY = 0xFFFFFFFF;	// subscribe: every key

// Topic flags
constexpr std::uint32_t MODULES_ONLY = 1u << 0;	// programs can't subscribe

// Kinds from KIND_RESERVED on belong to the event system itself
constexpr std::uint32_t KIND_RESERVED = 0xFFFFFF00;
constexpr std::uint32_t LOST = 0xFFFFFFFF;	// events were dropped (topic, key: ANY)
constexpr std::uint32_t CLOSED = 0xFFFFFFFE;	// the topic is gone (key: ANY)

// events::create_topic(name, flags) -> a new topic's Id; NONE if the name
// is empty, longer than 24 characters or taken, or the table is full
std::uint32_t create_topic(std::string_view name, std::uint32_t flags);

// events::find_topic(name) -> the topic's Id, NONE if there is none
std::uint32_t find_topic(std::string_view name);

// events::new_mailbox() -> a new mailbox (32 events) for the calling
// module; NONE if the table is full. A module keeps it for good.
std::uint32_t new_mailbox();

// events::caller_mailbox() -> the mailbox of the program this module call
// is for (made the first time; it goes when the program ends), NONE if no
// program is running. To subscribe a program on its behalf (fs::watch).
std::uint32_t caller_mailbox();

// events::subscribe(mailbox, topic, key) -> a subscription: mailbox gets
// topic's events with this key (ANY: all); NONE if mailbox or topic is
// unknown, mailbox is a program's and topic MODULES_ONLY, or the table is
// full
std::uint32_t subscribe(std::uint32_t mailbox, std::uint32_t topic, std::uint32_t key);

// events::unsubscribe(mailbox, subscription) -> false if subscription is
// unknown or wasn't made for mailbox: only the subscriber removes it
// (fs::unwatch passes caller_mailbox(), so a program only removes its own)
bool unsubscribe(std::uint32_t mailbox, std::uint32_t subscription);

// events::publish(topic, key, kind, first, count) -> false if topic is
// unknown or kind is reserved (KIND_RESERVED and up)
bool publish(std::uint32_t topic, std::uint32_t key, std::uint32_t kind, std::uint32_t first, std::uint32_t count);

// events::receive(mailbox, event) -> the oldest event of mailbox, through
// a byte span of exactly sizeof(Event); false if there is none (or mailbox
// is unknown, or the span has another size). Call the overload below.
bool receive(std::uint32_t mailbox, std::span<char> event);

inline bool receive(const std::uint32_t mailbox, Event &event)
{
	return receive(mailbox, std::span<char>{reinterpret_cast<char *>(&event), sizeof(event)});
}

} // namespace events
