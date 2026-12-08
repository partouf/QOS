// The process calls under picolibc (third_party/picolibc): the end of the
// program (_exit, what exit() calls after the atexit handlers and global
// destructors), signal and raise (abort's way out), system, sbrk (under
// malloc), who it is (getpid, the user and group IDs), getentropy and
// sched_yield.
//
// One file, so one object that every program links (_exit is always
// there): what nothing calls is dropped (--gc-sections), and getentropy is
// at hand for a weak reference, which on its own wouldn't pull an object
// out of libposix.a (OpenSSL's seeding refers to it that way).
#include "console.h"

#include <cpuid.h>
#include <errno.h>
#include <immintrin.h>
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

// getentropy (<unistd.h>) on the processor's random number generators, 32
// bits at a time:
//   - RDSEED (CPUID leaf 7, EBX bit 18), when there is one: the conditioned
//     output of the entropy source itself, meant for seeding generators
//     (which is what getentropy is for, OpenSSL's DRBG among them). It
//     runs dry under load, so as Intel advises a value is retried with a
//     pause in between, up to SEED_RETRY_LIMIT times.
//   - Otherwise RDRAND (CPUID leaf 1, ECX bit 30), the output of the
//     processor's DRBG; as Intel's manual suggests, up to RAND_RETRY_LIMIT
//     tries, failing that often means the generator is broken.
// EIO when the limit is reached, ENOSYS without either instruction.

namespace qos::posix::entropy::detail {

constexpr int SEED_RETRY_LIMIT = 100;
constexpr int RAND_RETRY_LIMIT = 10;
constexpr std::size_t MAX_LENGTH = 256;	// POSIX: at most 256 bytes per call

enum class Source { NONE, RDSEED, RDRAND };

Source source()
{
	unsigned int eax, ebx, ecx, edx;
	if (__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx) != 0 && (ebx & bit_RDSEED) != 0) {
		return Source::RDSEED;
	}
	if (__get_cpuid(1, &eax, &ebx, &ecx, &edx) != 0 && (ecx & bit_RDRND) != 0) {
		return Source::RDRAND;
	}
	return Source::NONE;
}

[[gnu::target("rdseed")]] bool seed_32(std::uint32_t &value)
{
	for (int attempt = 0; attempt < SEED_RETRY_LIMIT; ++attempt) {
		unsigned int seed;
		if (_rdseed32_step(&seed) != 0) {
			value = seed;
			return true;
		}
		_mm_pause();
	}
	return false;
}

[[gnu::target("rdrnd")]] bool random_32(std::uint32_t &value)
{
	for (int attempt = 0; attempt < RAND_RETRY_LIMIT; ++attempt) {
		unsigned int random;
		if (_rdrand32_step(&random) != 0) {
			value = random;
			return true;
		}
	}
	return false;
}

} // namespace qos::posix::entropy::detail

int getentropy(void *buffer, const size_t length)
{
	namespace detail = qos::posix::entropy::detail;
	if (length > detail::MAX_LENGTH) {
		errno = EINVAL;
		return -1;
	}
	const auto source = detail::source();
	if (source == detail::Source::NONE) {
		errno = ENOSYS;
		return -1;
	}
	auto *out = static_cast<unsigned char *>(buffer);
	for (std::size_t done = 0; done < length;) {
		std::uint32_t value;
		const bool got = source == detail::Source::RDSEED ? detail::seed_32(value) : detail::random_32(value);
		if (!got) {
			errno = EIO;
			return -1;
		}
		const std::size_t piece = length - done < sizeof(value) ? length - done : sizeof(value);
		std::memcpy(out + done, &value, piece);
		done += piece;
	}
	return 0;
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
