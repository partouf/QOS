// System calls (see qos/abi/syscall.h)
#include "qos/abi/syscall.h"
#include "qos/kernel/events.h"
#include "qos/idt.h"
#include "qos/memory.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/usermode.h"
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
	return id == qos::symbols::NONE || qos::symbols::modules_only(id) ? qos::syscall::ERROR : id;
}

// Events: every call works on the running program's own mailbox and topics
std::uint32_t event_topic(const std::uint32_t pointer, const std::uint32_t length, const bool create)
{
	// Copied first, so the program can't change it while it is used
	char name[qos::events::MAX_TOPIC_NAME];
	const auto *program = qos::program::current();
	if (program == nullptr || length > sizeof(name) || !qos::paging::user_readable(pointer, length)) {
		return qos::syscall::ERROR;
	}
	memcpy(name, reinterpret_cast<const void *>(pointer), length);
	const std::string_view text{name, length};
	if (create) {
		return qos::events::create_topic(text, program->id, 0);
	}
	const auto topic = qos::events::find_topic(text);
	return qos::events::for_programs(topic) ? topic : qos::syscall::ERROR;
}

std::uint32_t event_subscribe(const std::uint32_t topic, const std::uint32_t key)
{
	const auto *program = qos::program::current();
	if (program == nullptr) {
		return qos::syscall::ERROR;
	}
	return qos::events::subscribe(qos::events::open_mailbox(program->id), topic, key);
}

std::uint32_t event_unsubscribe(const std::uint32_t subscription)
{
	const auto *program = qos::program::current();
	return program != nullptr
			&& qos::events::unsubscribe(qos::events::open_mailbox(program->id), subscription, program->id)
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
	return qos::events::publish(program->id, event) ? 0 : qos::syscall::ERROR;
}

std::uint32_t event_receive(const std::uint32_t pointer)
{
	const auto *program = qos::program::current();
	qos::events::Event event;
	if (program == nullptr || !qos::paging::user_writable(pointer, sizeof(event))
		|| !qos::events::receive(qos::events::open_mailbox(program->id), event)) {
		return qos::syscall::ERROR;
	}
	memcpy(reinterpret_cast<void *>(pointer), &event, sizeof(event));
	return 0;
}

std::uint32_t debug_print(const std::uint32_t pointer, const std::uint32_t length)
{
	if (!qos::paging::user_readable(pointer, length)) {
		return qos::syscall::ERROR;
	}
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
		frame->eax = event_topic(frame->ebx, frame->ecx, true);
		break;
	case EVENT_FIND:
		frame->eax = event_topic(frame->ebx, frame->ecx, false);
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
	case EVENT_RECEIVE:
		frame->eax = event_receive(frame->ebx);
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
