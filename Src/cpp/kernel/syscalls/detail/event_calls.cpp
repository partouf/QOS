// The event calls: every one works on the running program's own mailbox and topics (see calls.h)
#include "calls.h"

#include "qos/abi/syscall.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/events.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/tasks.h"
#include "qos/memory.h"
#include "qos/modules/channels.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::syscall::detail {

// A topic name from the program, copied into name (so the program can't
// change it while it is used); its length, or ERROR if it isn't readable
// or too long
std::uint32_t copy_topic_name(const std::uintptr_t pointer, const std::uint32_t length,
	char (&name)[qos::events::MAX_TOPIC_NAME])
{
	if (length > sizeof(name) || !qos::paging::user_readable(pointer, length)) {
		return qos::syscall::ERROR;
	}
	memcpy(name, reinterpret_cast<const void *>(pointer), length);
	return length;
}

// flags: only MERGE (MODULES_ONLY means nothing for a program's topic)
std::uint32_t event_create_topic(const std::uintptr_t pointer, const std::uint32_t length, const std::uint32_t flags)
{
	char name[qos::events::MAX_TOPIC_NAME];
	const auto *program = qos::program::current();
	if (program == nullptr || (flags & ~qos::events::MERGE) != 0
		|| copy_topic_name(pointer, length, name) == qos::syscall::ERROR) {
		return qos::syscall::ERROR;
	}
	return qos::events::create_topic(std::string_view{name, length}, program->number, flags);
}

std::uint32_t event_find_topic(const std::uintptr_t pointer, const std::uint32_t length)
{
	char name[qos::events::MAX_TOPIC_NAME];
	if (qos::program::current() == nullptr || copy_topic_name(pointer, length, name) == qos::syscall::ERROR) {
		return qos::syscall::ERROR;
	}
	const auto topic = qos::events::find_topic(std::string_view{name, length});
	return qos::events::is_open_to_programs(topic) ? topic : qos::syscall::ERROR;
}

// Whether one of the running program's streams leads to this terminal: its
// starter gave it that, a program can't lead one there itself
bool leads_to_terminal(const std::uint32_t terminal)
{
	const auto terminal_of = qos::symbols::find_export<channels::terminal_of>();
	if (terminal_of == nullptr || terminal == static_cast<std::uint32_t>(channels::NOT_A_TERMINAL)) {
		return false;
	}
	for (const auto channel : {channels::IN, channels::OUT, channels::ERR}) {
		if (static_cast<std::uint32_t>(terminal_of(channel)) == terminal) {
			return true;
		}
	}
	return false;
}

std::uint32_t event_subscribe(const std::uint32_t topic, const std::uint32_t key)
{
	const auto *program = qos::program::current();
	if (program == nullptr || (qos::events::is_for_own_terminal(topic) && !leads_to_terminal(key))) {
		return qos::syscall::ERROR;
	}
	return qos::events::subscribe(qos::events::program_mailbox(program->number), topic, key);
}

std::uint32_t event_unsubscribe(const std::uint32_t subscription)
{
	const auto *program = qos::program::current();
	return program != nullptr
			&& qos::events::unsubscribe(qos::events::find_mailbox(program->number), subscription, program->number)
		? 0
		: qos::syscall::ERROR;
}

std::uint32_t event_publish(const std::uintptr_t pointer)
{
	const auto *program = qos::program::current();
	qos::events::Event event;
	if (program == nullptr || !qos::paging::user_readable(pointer, sizeof(event))) {
		return qos::syscall::ERROR;
	}
	memcpy(&event, reinterpret_cast<const void *>(pointer), sizeof(event));
	return qos::events::publish(program->number, event) ? 0 : qos::syscall::ERROR;
}

std::uint32_t event_receive(const std::uintptr_t pointer)
{
	const auto *program = qos::program::current();
	qos::events::Event event;
	if (program == nullptr || !qos::paging::user_writable(pointer, sizeof(event))
		|| !qos::events::receive(qos::events::find_mailbox(program->number), event)) {
		return qos::syscall::ERROR;
	}
	memcpy(reinterpret_cast<void *>(pointer), &event, sizeof(event));
	return 0;
}

// Wait until the program's mailbox has an event or timeout ticks went by
// (0: no timeout). Programs run on the APs, which get neither the timer nor
// the keyboard (both go to the boot processor, which publishes the events
// and counts the ticks): hlt would sleep there for good, so it polls,
// resting between polls (tasks::rest: halted with the AP's own timer, or
// on a shared core the other programs run), with interrupts allowed
// meanwhile (system calls run with them off): an IPI (cpu::run_on_all)
// must reach a program that waits here.
constexpr std::uint32_t EVENT_WAIT_REST_MICROSECONDS = 200;

std::uint32_t event_wait(const std::uint32_t timeout)
{
	const auto *program = qos::program::current();
	const auto mailbox = program != nullptr ? qos::events::find_mailbox(program->number) : qos::events::NONE;
	if (mailbox == qos::events::NONE) {
		return qos::syscall::ERROR;
	}
	const auto start = qos::apic::ticks();
	while (qos::events::waiting_count(mailbox) == 0) {
		if ((timeout != 0 && qos::apic::ticks() - start >= timeout)
			|| __atomic_load_n(&program->is_ending, __ATOMIC_ACQUIRE) != 0) {	// ends at its next call
			return qos::syscall::ERROR;
		}
		qos::tasks::rest(EVENT_WAIT_REST_MICROSECONDS);	// interrupts allowed meanwhile; other tasks run on a shared core
	}
	return 0;
}

} // namespace qos::syscall::detail
