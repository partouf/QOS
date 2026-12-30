#pragma once

// The interface of the event system (QKernel, Src/cpp/kernel/events.cpp,
// kernel side qos/kernel/events.h): messages, not callbacks. Plain C++: it needs
// nothing from QOS.
//
// A publisher creates a topic ("fs.files") and publishes events on it.
// Whoever wants them subscribes a mailbox (a queue of its own) to the
// topic, optionally for one key only, and takes them out with receive()
// when it likes; nothing of the subscriber runs when an event is
// published, but a flow that waits for one is woken (prepare_wait).
//
// An event is a small message: what happened (kind), what it is about
// (key, which subscriptions filter on) and 16 bytes of data whose meaning
// the topic defines. Larger data stays with the publisher (a file, a
// table) and the event says where to look. The kernel numbers the events
// of each topic (sequence), and every subscriber gets them in that order;
// nothing is merged, unless the topic was created with MERGE: then an
// event equal to the newest one waiting in a mailbox (apart from its
// sequence) is merged with it, for notifications like "these sectors
// changed" where one is as good as many. A full mailbox drops events and
// then gives one LOST, with how many were dropped. When a topic goes (a
// program that created it ends), its subscribers get CLOSED, and nothing
// more comes from it.
//
// The layout is the same for 32- and 64-bit code: fixed-width fields
// only, data 8-aligned. A pointer may travel in an event, at most one, in
// a data slot widened to 64 bits (data[1] = reinterpret_cast<std::uintptr_t>(p));
// it only means something to a reader that can see that memory (between
// modules: the kernel area; a program: its own memory). The topic says.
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
//   // publisher, after the action (the kernel sets the sequence)
//   events::publish(events::Event{topic, ata::SECTORS_WRITTEN, disk, 0, {lba, count}});
//   // subscriber, whenever it is called
//   events::Event event;
//   while (events::receive(mailbox, event)) { ... }

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace events {

struct alignas(8) Event {
	std::uint32_t topic;	// the topic's Id
	std::uint32_t kind;	// what happened; the topic defines its kinds
	std::uint32_t key;	// what it is about, e.g. a disk or a file; subscriptions filter on it
	std::uint32_t sequence;	// set by the kernel: +1 per event on the topic (wraps: compare b - a)
	std::uint64_t data[2];	// the message; its meaning belongs to the topic
};
// The same layout for 32- and 64-bit code (i386 would align a uint64_t
// member to 4 without alignas)
static_assert(sizeof(Event) == 32 && alignof(Event) == 8);
static_assert(offsetof(Event, topic) == 0 && offsetof(Event, kind) == 4 && offsetof(Event, key) == 8
	&& offsetof(Event, sequence) == 12 && offsetof(Event, data) == 16);

constexpr std::uint32_t NONE = 0xFFFFFFFF;	// no such topic / mailbox / subscription
constexpr std::uint32_t ANY = 0xFFFFFFFF;	// subscribe: every key

// Topic flags
constexpr std::uint32_t MODULES_ONLY = 1u << 0;	// programs can't subscribe
constexpr std::uint32_t MERGE = 1u << 1;	// an event equal to the newest waiting one is merged with it
constexpr std::uint32_t OWN_TERMINAL = 1u << 2;	// key: a terminal; programs subscribe only for one their IN, OUT or ERR leads to

// Kinds from KIND_RESERVED on belong to the event system itself
constexpr std::uint32_t KIND_RESERVED = 0xFFFFFF00;
constexpr std::uint32_t LOST = 0xFFFFFFFF;	// events were dropped: data[0] how many (topic NONE, key ANY)
constexpr std::uint32_t CLOSED = 0xFFFFFFFE;	// the topic is gone (key: ANY)

// events::create_topic(name, flags) -> a new topic's Id; NONE if the name
// is empty, longer than 24 characters or taken, or the table is full
[[nodiscard]] std::uint32_t create_topic(std::string_view name, std::uint32_t flags);

// events::find_topic(name) -> the topic's Id, NONE if there is none
[[nodiscard]] std::uint32_t find_topic(std::string_view name);

// events::new_mailbox() -> a new mailbox (32 events) for the calling
// module; NONE if the table is full. A module keeps it for good.
[[nodiscard]] std::uint32_t new_mailbox();

// events::caller_mailbox() -> the mailbox of the program this module call
// is for (made the first time; it goes when the program ends), NONE if no
// program is running. To subscribe a program on its behalf (fs::watch).
[[nodiscard]] std::uint32_t caller_mailbox();

// events::subscribe(mailbox, topic, key) -> a subscription: mailbox gets
// topic's events with this key (ANY: all); NONE if mailbox or topic is
// unknown, mailbox is a program's and topic MODULES_ONLY, or the table is
// full
[[nodiscard]] std::uint32_t subscribe(std::uint32_t mailbox, std::uint32_t topic, std::uint32_t key);

// events::unsubscribe(mailbox, subscription) -> false if subscription is
// unknown or wasn't made for mailbox: only the subscriber removes it
// (fs::unwatch passes caller_mailbox(), so a program only removes its own)
bool unsubscribe(std::uint32_t mailbox, std::uint32_t subscription);

// events::publish(event) -> puts event (its topic, kind, key and data;
// the kernel sets the sequence) into the subscribed mailboxes, through a
// byte span of exactly sizeof(Event); false if the topic is unknown, the
// kind is reserved (KIND_RESERVED and up) or the span has another size.
// Call the overload below.
[[nodiscard]] bool publish(std::span<const char> event);

[[nodiscard]] inline bool publish(const Event &event)
{
	return publish(std::span<const char>{reinterpret_cast<const char *>(&event), sizeof(event)});
}

// events::has_event(mailbox) -> whether receive would give one
[[nodiscard]] bool has_event(std::uint32_t mailbox);

// events::prepare_wait(mailbox) -> threads::prepare_wake (qos/modules/threads.h),
// with an event in mailbox waking the calling flow too: after it, look
// (receive, and whatever else counts), then threads::wait_for_wake(timeout), or
// threads::cancel_wake() if it was there. An event after prepare_wait isn't
// missed, also when another flow takes it out. Several flows may wait for one
// mailbox: each event wakes them all. False: no program to wait for, it is
// being ended, no such mailbox, or no room.
[[nodiscard]] bool prepare_wait(std::uint32_t mailbox);

// events::receive(mailbox, event) -> the oldest event of mailbox, through
// a byte span of exactly sizeof(Event); false if there is none (or mailbox
// is unknown, or the span has another size). Call the overload below.
[[nodiscard]] bool receive(std::uint32_t mailbox, std::span<char> event);

[[nodiscard]] inline bool receive(const std::uint32_t mailbox, Event &event)
{
	return receive(mailbox, std::span<char>{reinterpret_cast<char *>(&event), sizeof(event)});
}

} // namespace events
