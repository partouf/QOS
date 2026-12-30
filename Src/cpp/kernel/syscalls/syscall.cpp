// System calls (see qos/abi/syscall.h): where they come in and which
// handler carries each out (detail/calls.h)
#include "detail/calls.h"

#include "qos/abi/syscall.h"
#include "qos/cpuid.h"
#include "qos/idt.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/program_alarm.h"
#include "qos/kernel/programs.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/tasks.h"
#include "qos/kernel/usermode.h"
#include "qos/memory.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

extern "C" char SYSCALL_ENTRY[];	// syscall.inc
#if defined(__x86_64__)
extern "C" char SYSCALL_INSTRUCTION_ENTRY[];	// syscall.inc
#endif

namespace qos::syscall::detail {

constexpr std::uint8_t DPL_USER = 3;

std::uint32_t lookup(const std::uintptr_t pointer, const std::uint32_t length)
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

std::uint32_t debug_print(const std::uintptr_t pointer, const std::uint32_t length)
{
	if (!qos::paging::user_readable(pointer, length)) {
		return qos::syscall::ERROR;
	}
	const qos::screen::Line line;	// whole, also with programs printing on other processors
	vga_print(std::string_view{reinterpret_cast<const char *>(pointer), length});
	return length;
}

} // namespace qos::syscall::detail

namespace qos::syscall {

QOS_CALL void init()
{
	idt::set_gate(VECTOR, SYSCALL_ENTRY, detail::DPL_USER);
}

#if defined(__x86_64__)
QOS_CALL void prepare_core(const std::uintptr_t tss)
{
	constexpr std::uint32_t MSR_STAR = 0xC0000081;
	constexpr std::uint32_t MSR_LSTAR = 0xC0000082;
	constexpr std::uint32_t MSR_FMASK = 0xC0000084;
	constexpr std::uint32_t MSR_KERNEL_GS_BASE = 0xC0000102;
	constexpr std::uint64_t EFER_SCE = 1;
	constexpr std::uint64_t STAR_CODE_SHIFT = 32;	// SYSCALL's CS, its SS the next selector (KERNEL_STACK); no SYSRET
	// cleared at the entry: TF, IF, DF, NT, AC
	constexpr std::uint64_t CLEARED_FLAGS = 0x100 | 0x200 | 0x400 | 0x4000 | 0x40000;
	cpuid::write_msr(MSR_KERNEL_GS_BASE, tss);
	cpuid::write_msr(MSR_STAR, std::uint64_t{gdt::KERNEL_CODE} << STAR_CODE_SHIFT);
	cpuid::write_msr(MSR_LSTAR, reinterpret_cast<std::uintptr_t>(SYSCALL_INSTRUCTION_ENTRY));
	cpuid::write_msr(MSR_FMASK, CLEARED_FLAGS);
	cpuid::write_msr(cpuid::MSR_EFER, cpuid::read_msr(cpuid::MSR_EFER) | EFER_SCE);
}
#endif

QOS_CALL bool stays_on_caller(const std::uint32_t number)
{
	return number == EXIT || number == EXIT_THREAD || number == YIELD || number == EVENT_WAIT || number == PROGRAM || number == CLOCK
		|| number == PROTECT_PAGES || number == UNMAP_PAGES || number == LINUX_ENTRY || number == SET_THREAD_BASE
		|| number == COPY_PROGRAM || number == INTERRUPT_AT;
}

QOS_CALL std::uintptr_t carry_out(const std::uintptr_t number, const std::uintptr_t first, const std::uintptr_t second,
	const std::uintptr_t third)
{
	switch (number) {
	case EXIT:
		return detail::exit(first);
	case EXIT_THREAD:
		return detail::exit_thread(first);
	case LOOKUP:
		return detail::lookup(first, second);
	case GROW_HEAP: {
		const auto address = qos::program::grow_heap(first);
		return address != 0 ? address : ERROR;
	}
	case EVENT_CREATE:
		return detail::event_create_topic(first, second, third);
	case EVENT_FIND:
		return detail::event_find_topic(first, second);
	case EVENT_SUBSCRIBE:
		return detail::event_subscribe(first, second);
	case EVENT_UNSUBSCRIBE:
		return detail::event_unsubscribe(first);
	case EVENT_PUBLISH:
		return detail::event_publish(first);
	case EVENT_WAIT:
		return detail::event_wait(first);
	case EVENT_RECEIVE:
		return detail::event_receive(first);
	case LIMITS:
		return detail::limits_call(first);
	case CLOCK:
		return detail::clock_call(first, second);
	case SET_CLOCK:
		return detail::set_clock_call(first);
	case MAP_PAGES:
		return detail::map_pages_call(first, second, third);
	case TOKEN:
		return detail::token_call(first, second);
	case PROTECT_PAGES:
		return qos::program::protect_pages(first, second, static_cast<Protection>(third)) ? 0 : ERROR;
	case SET_THREAD_BASE:
		return qos::program::current() != nullptr
			? qos::usermode::set_thread_base(first, static_cast<qos::usermode::Base>(second)) : ERROR;
	case INTERRUPT_AT:
		return detail::interrupt_at_call(first, second, third);
	case UNMAP_PAGES:
		return qos::program::unmap_pages(first, second) ? 0 : ERROR;
	case LINUX_ENTRY:
		return detail::linux_entry_call(first);
	case PROGRAM:
		return detail::program_call();
	case YIELD:
		if (first == 0) {
			qos::tasks::yield();
		} else {
			qos::tasks::rest(first);
		}
		return 0;
	case RUN:
		return detail::run_call(first, second);
	case COPY_PROGRAM:
		return detail::copy_call(first, second, third);
	case STATUS:
		return detail::status_call(first, second);
	case END: {
		const auto *caller = qos::program::current();
		return static_cast<std::uint32_t>(qos::programs::end(caller != nullptr ? caller->number : ::programs::NONE, first));
	}
	case DEBUG_PRINT:
		return detail::debug_print(first, second);
	case DEBUG_SYMBOLS:
		qos::symbols::print();
		return qos::symbols::count();
	case DEBUG_PAGES:
		return qos::programs::print_pages(first) ? 0 : ERROR;
	default:
		return ERROR;
	}
}

} // namespace qos::syscall

// Where a call is carried out (qos/kernel/forwarded_calls.h): on the boot
// processor, handed over from a program's AP, unless it stays on the
// caller's core; the kernel's own calls (no program runs here) at once
QOS_C_CALL void syscall_handler(qos::syscall::Frame *frame)
{
	qos::usermode::end_if_asked(frame->cs);	// END: on its own core, at its next call
	constexpr std::uint32_t PRIVILEGE = 3;
	if ((frame->cs & PRIVILEGE) == PRIVILEGE && qos::syscall::detail::pass_to_linux_entry(*frame)) {
		return;
	}
	const auto *self = qos::cpu::current();
	const bool is_boot_processor = self == nullptr || self->number == 0;
	if (is_boot_processor || qos::program::current() == nullptr
		|| qos::syscall::stays_on_caller(qos::syscall::number_or_result(*frame))) {
		qos::syscall::number_or_result(*frame) = qos::syscall::carry_out(qos::syscall::number_or_result(*frame),
			qos::syscall::argument(*frame, 0), qos::syscall::argument(*frame, 1), qos::syscall::argument(*frame, 2));
	} else {
		qos::forwarded_calls::forward(*frame);
	}
	qos::usermode::end_if_asked(frame->cs);	// asked meanwhile (END_VECTOR found it in the kernel): before ring 3 again
	qos::program_alarm::go_on();
}
