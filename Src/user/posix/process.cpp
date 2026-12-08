// The process calls under picolibc (third_party/picolibc): the end of the
// program (_exit, what exit() calls after the atexit handlers and global
// destructors), signal and raise (abort's way out), system, sbrk (under
// malloc), who it is (getpid, the user and group IDs) and sched_yield.
// getentropy has a file of its own (entropy.cpp): it imports QKernel's
// module randomness, which only the programs that call it should need.
//
// One file, so one object that every program links (_exit is always
// there): what nothing calls is dropped (--gc-sections).
#include "console.h"

#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

#include "qos/abi/syscall.h"
#include "qos/runtime/heap.h"
#include "qos/runtime/program.h"
#include "qos/runtime/system_call.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace qos::posix::process::detail {

constexpr std::uintptr_t PAGE_SIZE = 4096;
constexpr std::uintptr_t GROW_MAX = 1024;	// pages per GROW_HEAP (qos/kernel/program.h)

// [start, brk) handed out by sbrk, [brk, end) grown but not handed out yet
std::uintptr_t start;
std::uintptr_t brk;
std::uintptr_t end;

void *failed(const int error)
{
	errno = error;
	return reinterpret_cast<void *>(-1);
}

} // namespace qos::posix::process::detail

void _exit(const int code)
{
	qos::posix::console::flush();
	qos::runtime::detail::flush_streams();
	qos::runtime::system_call(qos::syscall::EXIT, static_cast<std::uint32_t>(code));
	__builtin_unreachable();
}

// Signals only as a program raises them itself (QOS sends none): signal
// sets a handler, raise calls it, or with SIG_DFL ends the program with 128
// + the signal's number (as a shell reports it), or with SIG_IGN does
// nothing
namespace qos::posix::process::detail {

_sig_func_ptr handlers[NSIG];	// .bss: SIG_DFL

} // namespace qos::posix::process::detail

_sig_func_ptr signal(const int number, const _sig_func_ptr handler)
{
	namespace detail = qos::posix::process::detail;
	if (number <= 0 || number >= NSIG || number == SIGKILL || number == SIGSTOP || handler == SIG_ERR) {
		errno = EINVAL;
		return SIG_ERR;
	}
	const auto previous = detail::handlers[number];
	detail::handlers[number] = handler;
	return previous;
}

int raise(const int number)
{
	namespace detail = qos::posix::process::detail;
	if (number <= 0 || number >= NSIG) {
		errno = EINVAL;
		return -1;
	}
	const auto handler = detail::handlers[number];
	if (handler == SIG_IGN) {
		return 0;
	}
	if (handler == SIG_DFL) {
		_exit(128 + number);
	}
	detail::handlers[number] = SIG_DFL;	// as signal() semantics have it
	handler(number);
	return 0;
}

// No command processor: programs can't start programs yet
int system(const char *command)
{
	if (command == nullptr) {
		return 0;	// none
	}
	errno = ENOSYS;
	return -1;
}

// The program break, on top of the heap pages (qos::runtime::grow_heap,
// consecutive pages); never given back. A program that calls grow_heap
// itself must not use malloc as well.
void *sbrk(const std::ptrdiff_t increment)
{
	namespace detail = qos::posix::process::detail;
	if (detail::start == 0) {
		detail::start = reinterpret_cast<std::uintptr_t>(qos::runtime::grow_heap(0));
		if (detail::start == 0) {
			return detail::failed(ENOMEM);
		}
		detail::brk = detail::end = detail::start;
	}
	const std::uintptr_t old = detail::brk;
	if (increment < 0) {
		const auto decrement = static_cast<std::uintptr_t>(-increment);
		if (decrement > detail::brk - detail::start) {
			return detail::failed(EINVAL);
		}
		detail::brk -= decrement;
		return reinterpret_cast<void *>(old);
	}
	const std::uintptr_t wanted = detail::brk + static_cast<std::uintptr_t>(increment);
	if (wanted < detail::brk) {
		return detail::failed(ENOMEM);
	}
	while (detail::end < wanted) {
		std::uintptr_t pages = (wanted - detail::end + detail::PAGE_SIZE - 1) / detail::PAGE_SIZE;
		pages = pages < detail::GROW_MAX ? pages : detail::GROW_MAX;
		const auto grown = reinterpret_cast<std::uintptr_t>(qos::runtime::grow_heap(static_cast<std::uint32_t>(pages)));
		if (grown != detail::end) {
			return detail::failed(ENOMEM);	// refused (or someone else grew the heap)
		}
		detail::end += pages * detail::PAGE_SIZE;
	}
	detail::brk = wanted;
	return reinterpret_cast<void *>(old);
}


// Who the program is: its number (the system call PROGRAM). QOS has no
// users: everything runs as 0.
// The core to the next program on it (the system call YIELD with 0): on a
// shared core (Docs/Cooperative.md); elsewhere it returns at once
int sched_yield()
{
	qos::runtime::system_call(qos::syscall::YIELD, 0);
	return 0;
}

pid_t getpid()
{
	return static_cast<pid_t>(qos::runtime::system_call(qos::syscall::PROGRAM));
}

uid_t getuid()
{
	return 0;
}

uid_t geteuid()
{
	return 0;
}

gid_t getgid()
{
	return 0;
}

gid_t getegid()
{
	return 0;
}
