// Copies of the program, and waiting for them (children.h)
#include "children.h"
#include "files.h"
#include "memory.h"
#include "process.h"
#include "threads.h"
#include "translation.h"

#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace linux_layer::children::detail {

// Linux's clone flags
constexpr std::uint64_t SHARES_MEMORY = 0x100;		// CLONE_VM
constexpr std::uint64_t ORIGINAL_WAITS = 0x4000;	// CLONE_VFORK
constexpr std::uint64_t IS_THREAD = 0x10000;		// CLONE_THREAD
constexpr std::uint64_t TELL_ORIGINAL = 0x100000;	// CLONE_PARENT_SETTID
constexpr std::uint64_t TELL_COPY = 0x1000000;		// CLONE_CHILD_SETTID

// Not those that by themselves do nothing (or stop and continue, which QOS
// can't): CHLD, CONT, STOP, TSTP, TTIN, TTOU, URG, WINCH
bool ends_by_default(const std::uint32_t signal)
{
	constexpr std::uint32_t WITHOUT_END[] = {17, 18, 19, 20, 21, 22, 23, 28};
	return !std::ranges::contains(WITHOUT_END, signal);
}

std::vector<std::int32_t> signalling;	// copies whose SIGCHLD is still to come

} // namespace linux_layer::children::detail

namespace linux_layer::children {

void go_on(const Frame &from, const std::uintptr_t top)
{
	auto *const frame = reinterpret_cast<Frame *>(top) - 1;
	std::memcpy(frame, &from, sizeof(Frame));
#if defined(__x86_64__)
	frame->registers.rax = 0;	// what clone gives there
	asm volatile("mov rsp, %0\n\t"	// RSP is top once all is taken
		"pop rbp\n\t"
		"pop r15\n\t"
		"pop r14\n\t"
		"pop r13\n\t"
		"pop r12\n\t"
		"pop rbx\n\t"
		"pop rax\n\t"
		"pop rdi\n\t"
		"pop rsi\n\t"
		"pop rdx\n\t"
		"pop r10\n\t"
		"pop r8\n\t"
		"pop r9\n\t"
		"popfq\n\t"
		"pop rcx\n\t"
		"jmp rcx" : : "r"(frame) : "memory");
#else
	frame->registers.eax = 0;	// what clone gives there
	asm volatile("mov esp, %0\n\t"
		"pop eax\n\t"
		"pop ebx\n\t"
		"pop ecx\n\t"
		"pop edx\n\t"
		"pop esi\n\t"
		"pop edi\n\t"
		"pop ebp\n\t"
		"popfd\n\t"
		"ret" : : "r"(frame) : "memory");
#endif
	__builtin_unreachable();
}

const Frame &frame_of(const system_calls::Registers &registers)
{
	return *reinterpret_cast<const Frame *>(reinterpret_cast<const char *>(&registers) - offsetof(Frame, registers));
}

std::int32_t copy(const system_calls::Registers &registers)
{
	return clone(registers, 0, 0, nullptr, nullptr, 0);
}

std::int32_t clone(const system_calls::Registers &registers, const std::uint64_t flags, const std::uintptr_t stack,
	std::int32_t *const original_id, std::int32_t *const copy_id, const std::uintptr_t tls)
{
	if ((flags & detail::IS_THREAD) != 0) {
		return threads::start(registers, flags, stack, original_id, copy_id, tls);
	}
	if ((flags & detail::SHARES_MEMORY) != 0 && (flags & detail::ORIGINAL_WAITS) == 0) {
		return -translation::linux_error(ENOSYS);
	}
	files::prepare_for_copy();
	const auto &caller = threads::current();	// the thread that goes on in the copy
	const auto program = fork();
	if (program == 0) {
		threads::become_only(caller);
		detail::signalling.clear();	// the original's
	} else if (program != -1) {
		detail::signalling.push_back(program);
	}
	if (program != 0) {
		if (program != -1 && (flags & detail::TELL_ORIGINAL) != 0) {
			*original_id = program;
		}
		return translation::result_of(program);
	}
	if ((flags & detail::TELL_COPY) != 0) {
		*copy_id = getpid();
	}
	if (stack != 0) {
		threads::go_on_in_program();	// as the system call's end would
		go_on(frame_of(registers), stack);
	}
	return 0;
}

std::uintptr_t thread_base_of(const std::uint64_t flags, const std::uintptr_t thread_area)
{
	constexpr std::uint64_t SETTLS = 0x80000;	// CLONE_SETTLS
	if ((flags & SETTLS) == 0 || thread_area == 0) {
		return 0;
	}
#if defined(__x86_64__)
	return thread_area;	// FS's base itself
#else
	return reinterpret_cast<const memory::UserDescriptor *>(thread_area)->base;	// a struct user_desc
#endif
}

std::int32_t clone3(const system_calls::Registers &registers, const CloneArguments &arguments, const std::uint32_t size)
{
	if (size < sizeof(CloneArguments)) {
		return -EINVAL;
	}
	return clone(registers, arguments.flags, static_cast<std::uintptr_t>(arguments.stack + arguments.stack_size),
		reinterpret_cast<std::int32_t *>(static_cast<std::uintptr_t>(arguments.original_id)),
		reinterpret_cast<std::int32_t *>(static_cast<std::uintptr_t>(arguments.copy_id)), thread_base_of(arguments.flags,
			static_cast<std::uintptr_t>(arguments.thread_area)));
}

std::int32_t wait_for(const std::int32_t program, std::int32_t *const status, const std::uint32_t options)
{
	int own = 0;	// the numbers in it are Linux's too
	const auto ended = waitpid(program < -1 ? -1 : program, &own, static_cast<int>(options & WNOHANG));
	if (ended > 0) {
		std::erase(detail::signalling, ended);
		if (status != nullptr) {
			*status = own;
		}
	}
	return translation::result_of(ended);
}

bool note_ended()
{
	constexpr std::uint32_t CHILD_ENDED = 17;	// SIGCHLD
	const auto count = std::erase_if(detail::signalling, [](const std::int32_t program) {
		return qos::runtime::status(static_cast<std::uint32_t>(program)).status != qos::run::Status::RUNNING;
	});
	if (count == 0 || !process::has_handler(CHILD_ENDED)) {
		return false;
	}
	for (std::size_t i = 0; i < count; ++i) {
		threads::queue(threads::receiver_of(CHILD_ENDED), CHILD_ENDED, 0, 0, 0);
	}
	return true;
}

bool has_running()
{
	return !detail::signalling.empty();
}

std::int32_t wait_for_signal()
{
	constexpr std::uint32_t BETWEEN_LOOKS = 500;	// microseconds
	for (;;) {
		static_cast<void>(note_ended());
		if (threads::has_deliverable()) {
			return -translation::linux_error(EINTR);	// its handler runs at the end of the call
		}
		const threads::Unlocked unlocked;
		qos::runtime::rest(BETWEEN_LOOKS);
	}
}

void act_by_default(const std::uint32_t signal)
{
	constexpr std::uint32_t ENDED_BY = 128;
	if (detail::ends_by_default(signal)) {
		qos::runtime::exit(ENDED_BY + signal);
	}
}

std::int32_t send_signal(const std::int32_t program, const std::uint32_t signal)
{
	constexpr std::uint32_t MOST_SIGNALS = 64;
	if (signal > MOST_SIGNALS) {
		return -EINVAL;
	}
	if (program == getpid()) {
		if (signal != 0 && (threads::current().blocked & threads::bit_of(signal)) != 0) {
			threads::queue(threads::current(), signal, 0, getpid(), 0);	// blocked: once it isn't
			return 0;
		}
		if (signal != 0 && process::deliver(signal) == process::Delivered::BY_DEFAULT) {
			act_by_default(signal);
		}
		return 0;
	}
	if (program <= 0) {
		return -translation::linux_error(ESRCH);	// no process groups
	}
	return signal != 0 && !detail::ends_by_default(signal) ? translation::result_of(kill(program, 0))
		: translation::result_of(kill(program, signal == 0 ? 0 : SIGKILL));
}

} // namespace linux_layer::children
