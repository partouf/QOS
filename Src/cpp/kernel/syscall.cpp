// System calls (see qos/abi/syscall.h)
#include "qos/abi/arguments.h"
#include "qos/abi/limits.h"
#include "qos/abi/run.h"
#include "qos/abi/syscall.h"
#include "qos/modules/channels.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/programs.h"
#include "qos/kernel/tasks.h"
#include "qos/kernel/events.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/clock.h"
#include "qos/kernel/cpu.h"
#include "qos/cpuid.h"
#include "qos/idt.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/heap.h"
#include "qos/memory.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/usermode.h"
#include "qos/kernel/screen.h"
#include "qos/vga.h"

#include <cstdint>
#include <span>
#include <string_view>

extern "C" char SYSCALL_ENTRY[];	// syscall.inc
#if defined(__x86_64__)
extern "C" char SYSCALL_INSTRUCTION_ENTRY[];	// syscall.inc
#endif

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

// Events: every call works on the running program's own mailbox and topics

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

// prlimit: the request is read from the caller, old_limit written back
std::uint32_t limits_call(const std::uintptr_t pointer)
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
std::uint32_t clock_call(const std::uint32_t which, const std::uintptr_t pointer)
{
	if ((which != qos::syscall::UTC_CLOCK && which != qos::syscall::MONOTONIC_CLOCK)
		|| !qos::paging::user_writable(pointer, sizeof(std::int64_t))) {
		return qos::syscall::ERROR;
	}
	const std::int64_t time = which == qos::syscall::UTC_CLOCK ? qos::clock::utc() : qos::clock::monotonic();
	memcpy(reinterpret_cast<void *>(pointer), &time, sizeof(time));
	return 0;
}

// clock_settime, settimeofday: the UTC clock (and the RTC) to the
// caller's int64, for the system's groups and the daemons only
std::uint32_t set_clock_call(const std::uintptr_t pointer)
{
	const auto *caller = qos::program::current();
	if (caller != nullptr && caller->group > ::programs::GROUP_DAEMONS) {
		return qos::syscall::NOT_ALLOWED;
	}
	std::int64_t time;
	if (!qos::paging::user_readable(pointer, sizeof(time))) {
		return qos::syscall::ERROR;
	}
	memcpy(&time, reinterpret_cast<const void *>(pointer), sizeof(time));
	if (time < 0) {
		return qos::syscall::ERROR;
	}
	return qos::clock::set_utc(time) ? 0 : qos::syscall::RTC_NOT_SET;
}

// getpid: the calling program's number
std::uint32_t program_call()
{
	const auto *program = qos::program::current();
	return program != nullptr ? program->number : qos::syscall::ERROR;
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

// RUN's texts, copied out of the caller before anything is loaded (the
// loader switches to the new program's space, where the caller's pointers
// mean nothing). Carried out on the boot processor only, one call at a
// time: one set is enough. The arguments have the room the new program's
// stack has for them; the path and the files come onto the heap, as long
// as they are (HeapText).
struct RunTexts {
	char arguments[qos::run::MAX_ARGUMENTS];
	std::string_view argument_views[qos::arguments::MAX_COUNT];
};
constinit RunTexts run_texts = {};

// Bytes on the kernel heap for a call, given back at its end
class HeapText {
public:
	HeapText() = default;
	~HeapText() { qos::heap::free(bytes_); }
	HeapText(const HeapText &) = delete;
	HeapText &operator=(const HeapText &) = delete;

	// room for size bytes; false if the heap has none
	bool make(const std::uint32_t size)
	{
		bytes_ = static_cast<char *>(qos::heap::allocate(size));
		size_ = size;
		return bytes_ != nullptr;
	}
	std::span<char> span() const { return {bytes_, size_}; }

private:
	char *bytes_ = nullptr;
	std::uint32_t size_ = 0;
};

// length bytes at pointer from the caller into into; false if they aren't
// its memory or don't fit
bool copy_from_caller(const char *pointer, const std::uint32_t length, std::span<char> into, std::string_view &copied);

// The same onto the heap, as long as it is; false if it isn't the caller's
// memory or the heap has no room
bool copy_from_caller(const char *pointer, const std::uint32_t length, HeapText &into, std::string_view &copied)
{
	return (length == 0 || qos::paging::user_readable(reinterpret_cast<std::uintptr_t>(pointer), length)) && into.make(length)
		&& copy_from_caller(pointer, length, into.span(), copied);
}

bool copy_from_caller(const char *pointer, const std::uint32_t length, std::span<char> into, std::string_view &copied)
{
	if (length > into.size() || (length != 0 && !qos::paging::user_readable(reinterpret_cast<std::uintptr_t>(pointer), length))) {
		return false;
	}
	memcpy(into.data(), pointer, length);
	copied = std::string_view{into.data(), length};
	return true;
}

// The arguments as views: each ends with a '\0'; nothing if one doesn't or
// there are too many
std::span<const std::string_view> unpack_arguments(const std::string_view packed)
{
	std::uint32_t count = 0;
	std::uint32_t start = 0;
	for (std::uint32_t i = 0; i < packed.size(); ++i) {
		if (packed[i] != '\0') {
			continue;
		}
		if (count == qos::arguments::MAX_COUNT) {
			return {};
		}
		run_texts.argument_views[count++] = packed.substr(start, i - start);
		start = i + 1;
	}
	if (start != packed.size()) {
		return {};
	}
	return std::span<const std::string_view>{run_texts.argument_views, count};
}

// The daemons to any on the screen, every program to the remote ones it made
bool may_lead_to_terminal(const qos::program::Program &caller, const std::uint32_t terminal)
{
	if (terminal < channels::TERMINALS) {
		return caller.group <= ::programs::GROUP_DAEMONS;
	}
	const auto owns_remote = qos::symbols::find_export<channels::owns_remote>();
	return owns_remote != nullptr && owns_remote(caller.number, static_cast<channels::Terminal>(terminal));
}

// RUN: start a program as the caller asks, with its limits and streams
std::uint32_t run_call(const std::uintptr_t request_pointer, const std::uintptr_t number_pointer)
{
	using qos::run::Result;
	const auto *caller = qos::program::current();
	qos::run::Request request;
	if (caller == nullptr || !qos::paging::user_readable(request_pointer, sizeof(request))
		|| !qos::paging::user_writable(number_pointer, sizeof(std::uint32_t))) {
		return static_cast<std::uint32_t>(Result::INVALID);
	}
	memcpy(&request, reinterpret_cast<const void *>(request_pointer), sizeof(request));
	std::string_view path;
	std::string_view packed_arguments;
	std::string_view streams[3];
	HeapText path_text;
	HeapText stream_texts[3];
	const bool copied = copy_from_caller(request.path, request.path_length, path_text, path)
		&& copy_from_caller(request.arguments, request.arguments_length, run_texts.arguments, packed_arguments)
		&& copy_from_caller(request.in, request.in_length, stream_texts[0], streams[0])
		&& copy_from_caller(request.out, request.out_length, stream_texts[1], streams[1])
		&& copy_from_caller(request.err, request.err_length, stream_texts[2], streams[2]);
	const auto arguments = unpack_arguments(packed_arguments);
	if (copied && arguments.empty() && !packed_arguments.empty() && packed_arguments.back() == '\0') {
		return static_cast<std::uint32_t>(Result::ARGUMENTS_TOO_BIG);	// more than qos::arguments::MAX_COUNT
	}
	if (request.arguments_length > qos::run::MAX_ARGUMENTS) {
		return static_cast<std::uint32_t>(Result::ARGUMENTS_TOO_BIG);
	}
	if (!copied || path.empty() || (arguments.empty() && !packed_arguments.empty())
		|| request.sharing > qos::run::Sharing::ONLY || (request.flags & ~qos::run::APPEND) != 0
		|| (request.group != qos::run::CALLERS_GROUP && (request.group < caller->group || request.group > ::programs::GROUP_LOWEST))
		|| (request.terminal != qos::run::CALLERS_STREAMS
			&& !may_lead_to_terminal(*caller, request.terminal))) {
		return static_cast<std::uint32_t>(Result::INVALID);
	}
	qos::programs::Redirect redirect{streams[0], streams[1], streams[2], (request.flags & qos::run::APPEND) != 0};
	redirect.sharing = static_cast<::programs::Sharing>(request.sharing);
	redirect.parent = caller->number;
	redirect.limits = &caller->limits;	// LIMITS is carried out here too: nothing changes them meanwhile
	redirect.group = request.group == qos::run::CALLERS_GROUP ? caller->group : request.group;	// never more privilege
	if (request.terminal != qos::run::CALLERS_STREAMS) {
		redirect.terminal = request.terminal;
	}
	const auto started = qos::programs::start(::programs::IfNoFreeCore::DONT_RUN, path, arguments, redirect);
	if (started.result == Result::STARTED) {
		memcpy(reinterpret_cast<void *>(number_pointer), &started.number, sizeof(started.number));
	}
	return static_cast<std::uint32_t>(started.result);
}

// COPY_PROGRAM's arguments, and the caller's GS and its base, which only
// its own core has
struct CopyRequest {
	std::uintptr_t entry;
	std::uintptr_t stack;
	std::uint32_t sharing;
	qos::usermode::ThreadData thread_data;
};

// On the boot processor, as the caller
QOS_CALL std::uint32_t copy_on_boot_processor(void *argument)
{
	const auto &request = *static_cast<const CopyRequest *>(argument);
	const auto *caller = qos::program::current();
	if (caller == nullptr || request.sharing > static_cast<std::uint32_t>(qos::run::Sharing::ONLY)
		|| !qos::paging::user_readable(request.entry, 1)) {
		return qos::run::NO_COPY + static_cast<std::uint32_t>(qos::run::Result::INVALID);
	}
	const auto started = qos::programs::start_copy(*caller, request.entry, request.stack, request.thread_data,
		static_cast<::programs::Sharing>(request.sharing));
	return started.result == qos::run::Result::STARTED ? started.number
		: qos::run::NO_COPY + static_cast<std::uint32_t>(started.result);
}

// On the caller's core (stays_on_caller): the copy starts with its GS and base
std::uint32_t copy_call(const std::uintptr_t entry, const std::uintptr_t stack, const std::uint32_t sharing)
{
	CopyRequest request{entry, stack, sharing, qos::usermode::thread_data()};
	return qos::forwarded_calls::call(copy_on_boot_processor, &request);
}

// MAP_PAGES: private pages, or a shared block's (a token)
std::uint32_t map_pages_call(const std::uintptr_t address, const std::uint32_t count, const std::uint32_t token)
{
	if (token == 0) {
		return qos::program::map_pages(address, count) ? 0 : qos::syscall::ERROR;
	}
	switch (qos::program::map_shared_pages(address, count, token)) {
	case qos::shared_pages::Mapped::MAPPED:
		return 0;
	case qos::shared_pages::Mapped::CLAIMED:
		return qos::syscall::CLAIMED;
	default:
		return qos::syscall::ERROR;
	}
}

// TOKEN: a new one (0), or one derived from token
std::uint32_t token_call(const std::uint32_t token, const std::uint32_t right)
{
	const auto *program = qos::program::current();
	if (program == nullptr) {
		return qos::syscall::ERROR;
	}
	const auto made = token == 0 ? qos::shared_pages::make_token(program->number)
		: qos::shared_pages::derive_token(program->number, token, static_cast<qos::syscall::Protection>(right));
	return made != qos::shared_pages::NO_TOKEN ? made : qos::syscall::ERROR;
}

// STATUS: a program's state, and its exit code once it ended
std::uint32_t status_call(const std::uint32_t number, const std::uintptr_t exit_code_pointer)
{
	if (!qos::paging::user_writable(exit_code_pointer, sizeof(std::uint32_t))) {
		return qos::syscall::ERROR;
	}
	std::uint32_t exit_code = 0;
	const auto status = qos::programs::status(number, exit_code);
	if (status == qos::run::Status::ENDED) {
		memcpy(reinterpret_cast<void *>(exit_code_pointer), &exit_code, sizeof(exit_code));
	}
	return static_cast<std::uint32_t>(status);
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

std::uint32_t linux_entry_call(const std::uintptr_t address)
{
	auto *program = qos::program::caller();
	if (program == nullptr) {
		return qos::syscall::ERROR;
	}
	program->linux_entry = address;
	return 0;
}

// A Linux system call of a program with a LINUX_ENTRY: ring 3 goes on
// there, as after a CALL. False if it isn't one, or its stack has no room.
bool pass_to_linux_entry(qos::syscall::Frame &frame)
{
#if defined(__x86_64__)
	// The entry finds the address to go back to at [RSP], the caller's RSP
	// at [RSP + 8]: below the caller's red zone (128 bytes the System V ABI
	// lets a function use below RSP, which a SYSCALL leaves alone)
	constexpr std::uint64_t RED_ZONE = 128;
	constexpr std::uint64_t ALIGNMENT = 16;
	const auto *program = qos::program::current();
	if (frame.rax >= qos::syscall::FIRST || program == nullptr || program->linux_entry == 0 || frame.user_rsp < RED_ZONE + 2 * ALIGNMENT) {
		return false;
	}
	const std::uint64_t words[2] = {frame.rip, frame.user_rsp};
	const auto top = ((frame.user_rsp - RED_ZONE) & ~(ALIGNMENT - 1)) - sizeof(words);
	if (!qos::paging::user_writable(top, sizeof(words))) {
		return false;
	}
	memcpy(reinterpret_cast<void *>(top), words, sizeof(words));
	frame.user_rsp = top;
	frame.rip = program->linux_entry;	// no such code there: the program faults, not QKernel
	return true;
#else
	const auto *program = qos::program::current();
	if (frame.eax >= qos::syscall::FIRST || program == nullptr || program->linux_entry == 0
		|| !qos::paging::user_writable(frame.user_esp - sizeof(frame.eip), sizeof(frame.eip))) {
		return false;
	}
	frame.user_esp -= sizeof(frame.eip);
	memcpy(reinterpret_cast<void *>(frame.user_esp), &frame.eip, sizeof(frame.eip));
	frame.eip = program->linux_entry;	// no such code there: the program faults, not QKernel
	return true;
#endif
}

} // namespace qos::syscall::detail

using namespace qos::syscall::detail;

namespace qos::syscall {

QOS_CALL void init()
{
	idt::set_gate(VECTOR, SYSCALL_ENTRY, DPL_USER);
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
	return number == EXIT || number == YIELD || number == EVENT_WAIT || number == PROGRAM || number == CLOCK
		|| number == PROTECT_PAGES || number == UNMAP_PAGES || number == LINUX_ENTRY || number == SET_THREAD_BASE
		|| number == COPY_PROGRAM;
}

QOS_CALL std::uintptr_t carry_out(const std::uintptr_t number, const std::uintptr_t first, const std::uintptr_t second,
	const std::uintptr_t third)
{
	switch (number) {
	case EXIT:
		return exit(first);
	case LOOKUP:
		return lookup(first, second);
	case GROW_HEAP: {
		const auto address = qos::program::grow_heap(first);
		return address != 0 ? address : ERROR;
	}
	case EVENT_CREATE:
		return event_create_topic(first, second, third);
	case EVENT_FIND:
		return event_find_topic(first, second);
	case EVENT_SUBSCRIBE:
		return event_subscribe(first, second);
	case EVENT_UNSUBSCRIBE:
		return event_unsubscribe(first);
	case EVENT_PUBLISH:
		return event_publish(first);
	case EVENT_WAIT:
		return event_wait(first);
	case EVENT_RECEIVE:
		return event_receive(first);
	case LIMITS:
		return limits_call(first);
	case CLOCK:
		return clock_call(first, second);
	case SET_CLOCK:
		return set_clock_call(first);
	case MAP_PAGES:
		return map_pages_call(first, second, third);
	case TOKEN:
		return token_call(first, second);
	case PROTECT_PAGES:
		return qos::program::protect_pages(first, second, static_cast<Protection>(third)) ? 0 : ERROR;
	case SET_THREAD_BASE:
		return qos::program::current() != nullptr ? qos::usermode::set_thread_base(first) : ERROR;
	case UNMAP_PAGES:
		return qos::program::unmap_pages(first, second) ? 0 : ERROR;
	case LINUX_ENTRY:
		return linux_entry_call(first);
	case PROGRAM:
		return program_call();
	case YIELD:
		if (first == 0) {
			qos::tasks::yield();
		} else {
			qos::tasks::rest(first);
		}
		return 0;
	case RUN:
		return run_call(first, second);
	case COPY_PROGRAM:
		return copy_call(first, second, third);
	case STATUS:
		return status_call(first, second);
	case END: {
		const auto *caller = qos::program::current();
		return static_cast<std::uint32_t>(qos::programs::end(caller != nullptr ? caller->number : ::programs::NONE, first));
	}
	case DEBUG_PRINT:
		return debug_print(first, second);
	case DEBUG_SYMBOLS:
		qos::symbols::print();
		return qos::symbols::count();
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
	if ((frame->cs & PRIVILEGE) == PRIVILEGE && pass_to_linux_entry(*frame)) {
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
}
