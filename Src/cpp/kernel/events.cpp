// The event system, kernel side (see qos/kernel/events.h)
#include "qos/kernel/events.h"
#include "qos/kernel/threads.h"
#include "qos/spinlock.h"
#include "qos/memory.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace qos::events::detail {

// An Id is a slot index (low 8 bits) plus the slot's generation, which
// changes every time the slot is freed
constexpr std::uint32_t INDEX_BITS = 8;
static_assert(TOPICS <= (1u << INDEX_BITS) && MAILBOXES <= (1u << INDEX_BITS)
	&& SUBSCRIPTIONS <= (1u << INDEX_BITS));

struct Topic {
	bool used;
	std::uint32_t generation;
	Owner owner;
	std::uint32_t flags;
	char name[MAX_TOPIC_NAME];
	std::uint32_t name_length;
	std::uint32_t next_sequence;
};

struct Mailbox {
	bool used;
	std::uint32_t generation;
	Owner owner;
	Event events[MAILBOX_SIZE];	// a ring: count events from head on
	std::uint32_t head;
	std::uint32_t count;
	std::uint32_t lost_count;	// events dropped since the last LOST: LOST comes first
	bool is_waited_for;	// a flow prepared to wait since the last event: the next one wakes it
};

struct Subscription {
	bool used;
	std::uint32_t generation;
	Id mailbox;
	Id topic;
	std::uint32_t key;
};

// No member initialisers: zero, in .bss
// Every public function holds it while it uses the tables (interrupts
// off: the keyboard publishes from its handler). Only memory work happens
// under it, never anything slow. Taken before the locks of qos::threads and
// qos::tasks (waking).
SpinLock tables_lock;
Topic topics[TOPICS];
Mailbox mailboxes[MAILBOXES];
Subscription subscriptions[SUBSCRIPTIONS];

template <typename Slot, std::size_t N>
Id id_of(const Slot (&table)[N], const Slot &slot)
{
	return static_cast<Id>(&slot - table) | (slot.generation << INDEX_BITS);
}

// The slot an Id names, nullptr if it is out of range, free or of an
// earlier generation
template <typename Slot, std::size_t N>
Slot *slot_of(Slot (&table)[N], const Id id)
{
	const std::uint32_t index = id & ((1u << INDEX_BITS) - 1);
	if (id == NONE || index >= N || !table[index].used
		|| (table[index].generation & (NONE >> INDEX_BITS)) != id >> INDEX_BITS) {
		return nullptr;
	}
	return &table[index];
}

// A free slot, marked used (generation kept); nullptr if the table is full
template <typename Slot, std::size_t N>
Slot *take_slot(Slot (&table)[N])
{
	for (auto &slot : table) {
		if (!slot.used) {
			const auto generation = slot.generation;
			slot = Slot{};
			slot.used = true;
			slot.generation = generation;
			return &slot;
		}
	}
	return nullptr;
}

template <typename Slot>
void release_slot(Slot &slot)
{
	slot.used = false;
	++slot.generation;
}

// Equal apart from the sequence (what MERGE compares)
bool same_message(const Event &a, const Event &b)
{
	return a.topic == b.topic && a.kind == b.kind && a.key == b.key && a.data[0] == b.data[0] && a.data[1] == b.data[1];
}

// Into the mailbox, after everything waiting there (the order never
// changes). merge (a MERGE topic): an event equal to the newest waiting
// one replaces it (the newer sequence). Dropped and counted (LOST) if the
// mailbox is full. Wakes who waits for it.
void deliver(Mailbox &mailbox, const Event &event, const bool merge)
{
	if (merge && mailbox.count != 0) {
		auto &newest = mailbox.events[(mailbox.head + mailbox.count - 1) % MAILBOX_SIZE];
		if (same_message(newest, event)) {
			newest = event;
			return;
		}
	}
	if (mailbox.count == MAILBOX_SIZE) {
		++mailbox.lost_count;
	} else {
		mailbox.events[(mailbox.head + mailbox.count) % MAILBOX_SIZE] = event;
		++mailbox.count;
	}
	if (mailbox.is_waited_for) {
		mailbox.is_waited_for = false;
		threads::wake_for_mailbox(id_of(mailboxes, mailbox));
	}
}

// A topic and everything subscribed to it: CLOSED to each subscriber
// The lookups that public functions also use; the caller holds tables_lock
Id find_topic_held(const std::string_view name)
{
	for (const auto &topic : topics) {
		if (topic.used && std::string_view{topic.name, topic.name_length} == name) {
			return id_of(topics, topic);
		}
	}
	return NONE;
}

Id find_mailbox_held(const Owner program)
{
	for (const auto &mailbox : mailboxes) {
		if (mailbox.used && mailbox.owner == program && program != RING0) {
			return id_of(mailboxes, mailbox);
		}
	}
	return NONE;
}

bool is_open_to_programs_held(const Id topic)
{
	const auto *slot = slot_of(topics, topic);
	return slot != nullptr && (slot->flags & MODULES_ONLY) == 0;
}

void close_topic(Topic &topic)
{
	const auto id = id_of(topics, topic);
	const Event closed{id, ::events::CLOSED, ::events::ANY, topic.next_sequence, {0, 0}};
	for (auto &subscription : subscriptions) {
		if (subscription.used && subscription.topic == id) {
			if (auto *mailbox = slot_of(mailboxes, subscription.mailbox)) {
				deliver(*mailbox, closed, false);
			}
			release_slot(subscription);
		}
	}
	release_slot(topic);
}

} // namespace qos::events::detail

using namespace qos::events::detail;

namespace qos::events {

Id create_topic(const std::string_view name, const Owner owner, const std::uint32_t flags)
{
	const SpinLock::Hold hold{tables_lock};
	if (name.empty() || name.size() > MAX_TOPIC_NAME || find_topic_held(name) != NONE) {
		return NONE;
	}
	auto *topic = take_slot(topics);
	if (topic == nullptr) {
		return NONE;
	}
	topic->owner = owner;
	topic->flags = flags;
	memcpy(topic->name, name.data(), name.size());
	topic->name_length = name.size();
	return id_of(topics, *topic);
}

Id find_topic(const std::string_view name)
{
	const SpinLock::Hold hold{tables_lock};
	return find_topic_held(name);
}

bool is_open_to_programs(const Id topic)
{
	const SpinLock::Hold hold{tables_lock};
	return is_open_to_programs_held(topic);
}

bool is_for_own_terminal(const Id topic)
{
	const SpinLock::Hold hold{tables_lock};
	const auto *slot = slot_of(topics, topic);
	return slot != nullptr && (slot->flags & OWN_TERMINAL) != 0;
}

Id new_mailbox()
{
	const SpinLock::Hold hold{tables_lock};
	auto *mailbox = take_slot(mailboxes);
	if (mailbox == nullptr) {
		return NONE;
	}
	mailbox->owner = RING0;
	return id_of(mailboxes, *mailbox);
}

Id find_mailbox(const Owner program)
{
	const SpinLock::Hold hold{tables_lock};
	return find_mailbox_held(program);
}

Id program_mailbox(const Owner program)
{
	const SpinLock::Hold hold{tables_lock};
	if (program == RING0) {
		return NONE;
	}
	if (const auto found = find_mailbox_held(program); found != NONE) {
		return found;
	}
	auto *mailbox = take_slot(mailboxes);
	if (mailbox == nullptr) {
		return NONE;
	}
	mailbox->owner = program;
	return id_of(mailboxes, *mailbox);
}

Id subscribe(const Id mailbox, const Id topic, const std::uint32_t key)
{
	const SpinLock::Hold hold{tables_lock};
	const auto *mailbox_slot = slot_of(mailboxes, mailbox);
	const auto *topic_slot = slot_of(topics, topic);
	if (mailbox_slot == nullptr || topic_slot == nullptr || (mailbox_slot->owner != RING0 && !is_open_to_programs_held(topic))) {
		return NONE;
	}
	auto *subscription = take_slot(subscriptions);
	if (subscription == nullptr) {
		return NONE;
	}
	subscription->mailbox = mailbox;
	subscription->topic = topic;
	subscription->key = key;
	return id_of(subscriptions, *subscription);
}

bool unsubscribe(const Id mailbox, const Id subscription, const Owner caller)
{
	const SpinLock::Hold hold{tables_lock};
	auto *slot = slot_of(subscriptions, subscription);
	if (slot == nullptr || slot->mailbox != mailbox) {
		return false;
	}
	const auto *mailbox_slot = slot_of(mailboxes, mailbox);
	if (mailbox_slot == nullptr || (caller != RING0 && mailbox_slot->owner != caller)) {
		return false;
	}
	release_slot(*slot);
	return true;
}

bool publish(const Owner caller, Event event)
{
	const SpinLock::Hold hold{tables_lock};
	auto *topic = slot_of(topics, event.topic);
	if (topic == nullptr || event.kind >= ::events::KIND_RESERVED || (caller != RING0 && topic->owner != caller)) {
		return false;
	}
	event.sequence = topic->next_sequence++;
	const bool merge = (topic->flags & ::events::MERGE) != 0;
	for (const auto &subscription : subscriptions) {
		if (subscription.used && subscription.topic == event.topic
			&& (subscription.key == ::events::ANY || subscription.key == event.key)) {
			if (auto *mailbox = slot_of(mailboxes, subscription.mailbox)) {
				deliver(*mailbox, event, merge);
			}
		}
	}
	return true;
}

bool receive(const Id mailbox, Event &event)
{
	const SpinLock::Hold hold{tables_lock};
	auto *mailbox_slot = slot_of(mailboxes, mailbox);
	if (mailbox_slot == nullptr) {
		return false;
	}
	if (mailbox_slot->lost_count != 0) {
		event = Event{NONE, ::events::LOST, ::events::ANY, 0, {mailbox_slot->lost_count, 0}};
		mailbox_slot->lost_count = 0;
		return true;
	}
	if (mailbox_slot->count == 0) {
		return false;
	}
	event = mailbox_slot->events[mailbox_slot->head];
	mailbox_slot->head = (mailbox_slot->head + 1) % MAILBOX_SIZE;
	--mailbox_slot->count;
	return true;
}

void release(const Owner program)
{
	const SpinLock::Hold hold{tables_lock};
	for (auto &topic : topics) {
		if (topic.used && topic.owner == program) {
			close_topic(topic);
		}
	}
	for (auto &mailbox : mailboxes) {
		if (mailbox.used && mailbox.owner == program) {
			const auto id = id_of(mailboxes, mailbox);
			for (auto &subscription : subscriptions) {
				if (subscription.used && subscription.mailbox == id) {
					release_slot(subscription);
				}
			}
			release_slot(mailbox);
		}
	}
}

bool prepare_wait(const Id mailbox)
{
	if (!threads::prepare_wake(mailbox)) {
		return false;
	}
	{
		const SpinLock::Hold hold{tables_lock};
		if (auto *mailbox_slot = slot_of(mailboxes, mailbox)) {
			mailbox_slot->is_waited_for = true;
			return true;
		}
	}
	threads::cancel_wake();
	return false;
}

std::uint32_t waiting_count(const Id mailbox)
{
	const SpinLock::Hold hold{tables_lock};
	const auto *mailbox_slot = slot_of(mailboxes, mailbox);
	return mailbox_slot == nullptr ? 0 : mailbox_slot->count + (mailbox_slot->lost_count != 0 ? 1 : 0);
}

} // namespace qos::events
