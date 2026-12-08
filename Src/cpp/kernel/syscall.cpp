// System calls (see qos/abi/syscall.h)
#include "qos/abi/limits.h"
#include "qos/abi/syscall.h"
#include "qos/kernel/tasks.h"
#include "qos/kernel/events.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/clock.h"
#include "qos/idt.h"
#include "qos/memory.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/usermode.h"
#include "qos/kernel/screen.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

extern "C" char SYSCALL_ENTRY[];	// syscall.inc

// Internal to this file
namespace qos::syscall::detail {

constexpr std::uint8_t DPL_USER = 3;

std::uint32_t exit(const std::uint32_t code)
{
	if (!qos::usermode::running()) {
		return qos::syscall::ERROR;	// called by the kernel itself
	}
	qos::usermode::exit(code);		// back into usermode::run(), doesn't return
}

std::uint32_t lookup(const std::uint32_t pointer, const std::uint32_t length)
{
	// Copied first, so the program can't change it while it is compared
	char name[qos::symbols::MAX_MANGLED_NAME];
	if (length > sizeof(name) || !qos::paging::user_readable(pointer, length)) {
		return qos::syscall::ERROR;
	}
	memcpy(name, reinterpret_cast<const void *>(pointer), length);
	const auto id = qos::symbols::lookup(std::string_view{name, length});
	return id == qos::symbols::NONE || qos::symbols::is_modules_only(id) ? qos::syscall::ERROR : id;
}

// Events: every call works on the running program's own mailbox and topics

// A topic name from the program, copied into name (so the program can't
// change it while it is used); its length, or ERROR if it isn't readable
// or too long
std::uint32_t copy_topic_name(const std::uint32_t pointer, const std::uint32_t length,
	char (&name)[qos::events::MAX_TOPIC_NAME])
{
	if (length > sizeof(name) || !qos::paging::user_readable(pointer, length)) {
		return qos::syscall::ERROR;
	}
	memcpy(name, reinterpret_cast<const void *>(pointer), length);
	return length;
}

// flags: only MERGE (MODULES_ONLY means nothing for a program's topic)
std::uint32_t event_create_topic(const std::uint32_t pointer, const std::uint32_t length, const std::uint32_t flags)
{
	char name[qos::events::MAX_TOPIC_NAME];
	const auto *program = qos::program::current();
	if (program == nullptr || (flags & ~qos::events::MERGE) != 0
		|| copy_topic_name(pointer, length, name) == qos::syscall::ERROR) {
		return qos::syscall::ERROR;
	}
	return qos::events::create_topic(std::string_view{name, length}, program->number, flags);
}

std::uint32_t event_find_topic(const std::uint32_t pointer, const std::uint32_t length)
{
	char name[qos::events::MAX_TOPIC_NAME];
	if (qos::program::current() == nullptr || copy_topic_name(pointer, length, name) == qos::syscall::ERROR) {
		return qos::syscall::ERROR;
	}
	const auto topic = qos::events::find_topic(std::string_view{name, length});
	return qos::events::is_open_to_programs(topic) ? topic : qos::syscall::ERROR;
}

std::uint32_t event_subscribe(const std::uint32_t topic, const std::uint32_t key)
{
	const auto *program = qos::program::current();
	if (program == nullptr) {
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

std::uint32_t event_publish(const std::uint32_t pointer)
{
	const auto *program = qos::program::current();
	qos::events::Event event;
	if (program == nullptr || !qos::paging::user_readable(pointer, sizeof(event))) {
		return qos::syscall::ERROR;
	}
	memcpy(&event, reinterpret_cast<const void *>(pointer), sizeof(event));
	return qos::events::publish(program->number, event) ? 0 : qos::syscall::ERROR;
}

// prlimit: the request is read from the caller, old_limit written back
std::uint32_t limits_call(const std::uint32_t pointer)
{
	qos::limits::Request request;
	if (!qos::paging::user_writable(pointer, sizeof(request))) {
		return qos::limits::BAD_REQUEST;
	}
	memcpy(&request, reinterpret_cast<const void *>(pointer), sizeof(request));
	const auto result = qos::program::limit(request.program, static_cast<qos::limits::Resource>(request.resource),
		request.has_new_limit != 0 ? &request.new_limit : nullptr, request.old_limit);
	if (result == qos::limits::OK) {
		memcpy(reinterpret_cast<void *>(pointer), &request, sizeof(request));
	}
	return result;
}

// gettimeofday, clock_gettime: one of the clocks into the caller's int64
std::uint32_t clock_call(const std::uint32_t which, const std::uint32_t pointer)
{
	if ((which != qos::syscall::UTC_CLOCK && which != qos::syscall::MONOTONIC_CLOCK)
		|| !qos::paging::user_writable(pointer, sizeof(std::int64_t))) {
		return qos::syscall::ERROR;
	}
	const std::int64_t time = which == qos::syscall::UTC_CLOCK ? qos::clock::utc() : qos::clock::monotonic();
	memcpy(reinterpret_cast<void *>(pointer), &time, sizeof(time));
	return 0;
}

// getpid: the calling program's number
std::uint32_t program_call()
{
	const auto *program = qos::program::current();
	return program != nullptr ? program->number : qos::syscall::ERROR;
}

std::uint32_t event_receive(const std::uint32_t pointer)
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
		if (timeout != 0 && qos::apic::ticks() - start >= timeout) {
			return qos::syscall::ERROR;
		}
		qos::tasks::rest(EVENT_WAIT_REST_MICROSECONDS);	// interrupts allowed meanwhile; other tasks run on a shared core
	}
	return 0;
}

std::uint32_t debug_print(const std::uint32_t pointer, const std::uint32_t length)
{
	if (!qos::paging::user_readable(pointer, length)) {
		return qos::syscall::ERROR;
	}
	const qos::screen::Line line;	// whole, also with programs printing on other processors
	vga_print(std::string_view{reinterpret_cast<const char *>(pointer), length});
	return length;
}

} // namespace qos::syscall::detail

using namespace qos::syscall::detail;

namespace qos::syscall {

QOS_CALL void init()
{
	idt::set_gate(VECTOR, SYSCALL_ENTRY, DPL_USER);
}

} // namespace qos::syscall

QOS_C_CALL void syscall_handler(qos::syscall::Frame *frame)
{
	using namespace qos::syscall;
	switch (frame->eax) {
	case EXIT:
		frame->eax = exit(frame->ebx);
		break;
	case LOOKUP:
		frame->eax = lookup(frame->ebx, frame->ecx);
		break;
	case GROW_HEAP: {
		const auto address = qos::program::grow_heap(frame->ebx);
		frame->eax = address != 0 ? address : ERROR;
		break;
	}
	case EVENT_CREATE:
		frame->eax = event_create_topic(frame->ebx, frame->ecx, frame->edx);
		break;
	case EVENT_FIND:
		frame->eax = event_find_topic(frame->ebx, frame->ecx);
		break;
	case EVENT_SUBSCRIBE:
		frame->eax = event_subscribe(frame->ebx, frame->ecx);
		break;
	case EVENT_UNSUBSCRIBE:
		frame->eax = event_unsubscribe(frame->ebx);
		break;
	case EVENT_PUBLISH:
		frame->eax = event_publish(frame->ebx);
		break;
	case EVENT_WAIT:
		frame->eax = event_wait(frame->ebx);
		break;
	case EVENT_RECEIVE:
		frame->eax = event_receive(frame->ebx);
		break;
	case LIMITS:
		frame->eax = limits_call(frame->ebx);
		break;
	case CLOCK:
		frame->eax = clock_call(frame->ebx, frame->ecx);
		break;
	case PROGRAM:
		frame->eax = program_call();
		break;
	case YIELD:
		if (frame->ebx == 0) {
			qos::tasks::yield();
		} else {
			qos::tasks::rest(frame->ebx);
		}
		frame->eax = 0;
		break;
	case DEBUG_PRINT:
		frame->eax = debug_print(frame->ebx, frame->ecx);
		break;
	case DEBUG_SYMBOLS:
		qos::symbols::print();
		frame->eax = qos::symbols::count();
		break;
	default:
		frame->eax = ERROR;
		break;
	}
}
