#pragma once

// The event system, kernel side (QKernel, Src/cpp/kernel/events.cpp). What
// events are and how they behave: qos/modules/events.h.
//
//   const auto topic = qos::events::create_topic("ata.sectors"sv, qos::events::RING0, qos::events::MODULES_ONLY);
//   const auto mailbox = qos::events::new_mailbox();
//   qos::events::subscribe(mailbox, topic, events::ANY);
//   qos::events::publish(qos::events::RING0, events::Event{topic, WRITTEN, 0, 0, {5, 1}});
//   events::Event event;
//   while (qos::events::receive(mailbox, event)) { ... }
//
// Owners: a program's number (program::Program::number, never reused), or
// RING0 for the kernel and modules (trusted: they may publish on any topic
// and use any mailbox); a program
// may only publish on its own topics and has one mailbox. A subscription
// is only removed through the mailbox that made it (for a program: its
// own); the kernel can't tell modules apart in a direct call, so for ring
// 0 the mailbox is the proof. release(program) removes everything a program
// owns when it ends: its topics (their subscribers get CLOSED), its
// subscriptions and its mailbox.
//
// Safe on several processors and from interrupt handlers (the keyboard
// publishes from its handler): every function holds the tables' lock
// (qos::SpinLock::Hold, interrupts off) while it works on them, which is
// only memory work.
//
// Fixed tables: TOPICS topics, MAILBOXES mailboxes
// of MAILBOX_SIZE events, SUBSCRIPTIONS subscriptions. Ids carry a
// generation, so an Id of something that is gone stays invalid when its
// slot is used again.

#include "qos/qos.h"
#include "qos/modules/events.h"

#include <cstdint>
#include <string_view>

namespace qos::events {

using Event = ::events::Event;
using Id = std::uint32_t;
using Owner = std::uint32_t;	// a program's number, or RING0
constexpr Owner RING0 = 0;
constexpr Id NONE = ::events::NONE;

constexpr std::uint32_t TOPICS = 32;
constexpr std::uint32_t MAILBOXES = 32;
constexpr std::uint32_t MAILBOX_SIZE = 32;	// events
constexpr std::uint32_t SUBSCRIPTIONS = 128;
constexpr std::uint32_t MAX_TOPIC_NAME = 24;

constexpr std::uint32_t MODULES_ONLY = ::events::MODULES_ONLY;	// topic flag: programs can't subscribe
constexpr std::uint32_t MERGE = ::events::MERGE;		// topic flag: equal events merge in a mailbox
constexpr std::uint32_t OWN_TERMINAL = ::events::OWN_TERMINAL;	// topic flag: programs only for their own terminals (the system call checks)

// A new topic owned by owner; NONE if the name is empty, too long or
// taken, or the table is full
Id create_topic(std::string_view name, Owner owner, std::uint32_t flags);
// The topic with this name, NONE if there is none
Id find_topic(std::string_view name);
// Whether a program may subscribe to it (it exists and isn't MODULES_ONLY)
bool is_open_to_programs(Id topic);
// Whether it exists and is OWN_TERMINAL
bool is_for_own_terminal(Id topic);

// A new mailbox for ring 0 (as many as wanted); NONE if the table is full
Id new_mailbox();

// The program's mailbox, made the first time; NONE if the table is full
Id program_mailbox(Owner program);

// The program's mailbox if it has one, NONE if not (never makes one)
Id find_mailbox(Owner program);

// Subscribe mailbox to topic's events with this key (::events::ANY: all);
// NONE if either is unknown, a program's mailbox for a MODULES_ONLY topic
// or the table is full. Subscribing twice gives two subscriptions.
Id subscribe(Id mailbox, Id topic, std::uint32_t key);
// Only from the mailbox that subscribed: false if subscription is unknown,
// isn't mailbox's, or caller is a program and mailbox isn't its own
bool unsubscribe(Id mailbox, Id subscription, Owner caller);

// Put event in every subscribed mailbox (event.topic says which topic),
// with the topic's next sequence number; false if the topic is unknown,
// the kind is reserved, or caller is a program that doesn't own the topic
bool publish(Owner caller, Event event);

// How many events wait in mailbox (LOST counts as one); 0 if there is no such mailbox
std::uint32_t waiting_count(Id mailbox);

// The calling flow gets ready to wait for an event in mailbox:
// ::events::prepare_wait. Not under a lock.
bool prepare_wait(Id mailbox);

// The oldest event of mailbox; false if there is none (or no such mailbox)
bool receive(Id mailbox, Event &event);

// Everything program owns: its topics (CLOSED to their subscribers),
// subscriptions and mailbox
void release(Owner program);

// Register QKernel's exports as the module "events" (events_module.cpp,
// interface qos/modules/events.h); before any module is loaded
QOS_CALL bool register_exports();

} // namespace qos::events
