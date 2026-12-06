// The process calls under picolibc (third_party/picolibc): the end of the
// program (_exit, what exit() calls after the atexit handlers and global
// destructors), raise (abort's way out) and sbrk (under malloc).
#include "console.h"

#include <errno.h>
#include <signal.h>
#include <unistd.h>

#include "qos/abi/syscall.h"
#include "qos/runtime/heap.h"
#include "qos/runtime/program.h"
#include "qos/runtime/system_call.h"

#include <cstddef>
#include <cstdint>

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

// No signals: the program ends with 128 + the signal's number, as a shell
// reports it
int raise(const int signal)
{
	_exit(128 + signal);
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
