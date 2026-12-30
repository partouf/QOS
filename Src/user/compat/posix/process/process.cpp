// The process calls under picolibc (third_party/picolibc): the end of the
// program (_exit, what exit() calls after the atexit handlers and global
// destructors), signal and raise (abort's way out), system, sbrk (under
// malloc), who it is (getpid, the user and group IDs) and sched_yield;
// and what QOS doesn't have, failing as POSIX lets it (execve, process
// groups, sigaltstack; fork and waitpid: fork.cpp); kill of another program through
// the system call END; and
// sigaction and sigprocmask on signal's table; sysconf and confstr.
// getentropy has a file of its own (entropy.cpp): it imports QKernel's
// module randomness, which only the programs that call it should need.
//
// One file, so one object that every program links (_exit is always
// there): what nothing calls is dropped (--gc-sections).
#include "console.h"
#include "descriptors.h"

#include <errno.h>
#include <grp.h>
#include <sched.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/times.h>
#include <sys/wait.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "qos/abi/syscall.h"
#include "qos/modules/memory.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/heap.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/user.h"
#include "qos/runtime/system_call.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

// 0 with a module userenv of before users
namespace userenv {
[[gnu::weak, gnu::nodirect_extern_access]] std::uint32_t user_text(std::uint32_t uid, UserText which, std::span<char> buffer);
} // namespace userenv

namespace qos::posix::process::detail {

constexpr std::uintptr_t PAGE_SIZE = 4096;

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
// Set by sigaction with SA_SIGINFO (called with no siginfo), instead of handlers
void (*info_handlers[NSIG])(int, siginfo_t *, void *);
sigset_t blocked;	// sigprocmask's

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
	detail::info_handlers[number] = nullptr;
	return previous;
}

int raise(const int number)
{
	namespace detail = qos::posix::process::detail;
	if (number <= 0 || number >= NSIG) {
		errno = EINVAL;
		return -1;
	}
	if (const auto info_handler = detail::info_handlers[number]) {
		detail::info_handlers[number] = nullptr;	// as signal() semantics have it
		info_handler(number, nullptr, nullptr);
		return 0;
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

// sigaction on signal's table: the handler (sa_handler; with SA_SIGINFO
// sa_sigaction, which raise calls with no siginfo) and nothing else (no
// mask, no flags kept: QOS delivers no signal raise doesn't)
int sigaction(const int number, const struct sigaction *__restrict action, struct sigaction *__restrict old)
{
	namespace detail = qos::posix::process::detail;
	if (number <= 0 || number >= NSIG || (action != nullptr && (number == SIGKILL || number == SIGSTOP))) {
		errno = EINVAL;
		return -1;
	}
	if (old != nullptr) {
		*old = {};
		if (detail::info_handlers[number] != nullptr) {
			old->sa_sigaction = detail::info_handlers[number];
			old->sa_flags = SA_SIGINFO;
		} else {
			old->sa_handler = detail::handlers[number];
		}
	}
	if (action != nullptr) {
		const bool takes_info = (action->sa_flags & SA_SIGINFO) != 0;
		detail::info_handlers[number] = takes_info ? action->sa_sigaction : nullptr;
		detail::handlers[number] = takes_info ? SIG_DFL : action->sa_handler;
	}
	return 0;
}

// Wait for a signal with mask in place: QOS delivers none that raise
// doesn't, and raise can't be called while this waits, so it waits for
// good (resting, as nanosleep does), as a program waiting for a signal
// that never comes would elsewhere
int sigsuspend(const sigset_t *)
{
	for (;;) {
		const struct timespec rest{3600, 0};
		nanosleep(&rest, nullptr);
	}
}

// The mask is kept and reported; with nothing to deliver it changes nothing
int sigprocmask(const int how, const sigset_t *__restrict set, sigset_t *__restrict old)
{
	namespace detail = qos::posix::process::detail;
	if (old != nullptr) {
		*old = detail::blocked;
	}
	if (set == nullptr) {
		return 0;
	}
	switch (how) {
	case SIG_BLOCK:
		detail::blocked |= *set;
		return 0;
	case SIG_UNBLOCK:
		detail::blocked &= ~*set;
		return 0;
	case SIG_SETMASK:
		detail::blocked = *set;
		return 0;
	default:
		errno = EINVAL;
		return -1;
	}
}

// No command processor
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
	if (detail::end < wanted) {	// one GROW_HEAP: all of it or nothing (a refusal keeps no pages)
		const std::uintptr_t pages = (wanted - detail::end + detail::PAGE_SIZE - 1) / detail::PAGE_SIZE;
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

// What QOS can say: the page size, how many descriptors a program may have
// open, the clock's ticks (times(): CLOCKS_PER_SEC), one processor (a
// program runs on one) and the physical memory's pages, usable and free
// (the module memory); anything else: -1 with EINVAL, as POSIX has it
// for a name the system doesn't know
long sysconf(const int name)
{
	switch (name) {
	case _SC_PAGESIZE:
		return 4096;
	case _SC_OPEN_MAX:
		return qos::posix::descriptors::limit();
	case _SC_CLK_TCK:
		return CLOCKS_PER_SEC;
	case _SC_NPROCESSORS_CONF:
	case _SC_NPROCESSORS_ONLN:
		return 1;
	case _SC_PHYS_PAGES:	// the RAM there is to use (frames of 4KB, the page size)
		return memory::usable_frames();
	case _SC_AVPHYS_PAGES:
		return memory::free_frames();
	default:
		errno = EINVAL;
		return -1;
	}
}

// Only _CS_PATH: where the standard programs are (as execvp's default,
// without the Linux layer's directory). Returns the value's size with its
// terminating zero; a buffer too short gets as much as fits, terminated.
size_t confstr(const int name, char *buffer, const size_t length)
{
	if (name != _CS_PATH) {
		errno = EINVAL;
		return 0;
	}
	constexpr std::string_view standard_path = "/bin:/sbin:/data/bin";
	if (buffer != nullptr && length > 0) {
		const auto copied = std::min(length - 1, standard_path.size());
		standard_path.copy(buffer, copied);
		buffer[copied] = '\0';
	}
	return standard_path.size() + 1;
}

int sched_get_priority_min(int)
{
	return 0;
}

int sched_get_priority_max(int)
{
	return 0;
}

pid_t getpid()
{
	return static_cast<pid_t>(qos::runtime::program_number());
}

uid_t getuid()
{
	return qos::runtime::user_id();
}

uid_t geteuid()
{
	return getuid();
}

gid_t getgid()
{
	return qos::runtime::group_id();
}

gid_t getegid()
{
	return getgid();
}

int getgroups(const int size, gid_t *groups)
{
	const auto further = qos::runtime::user().groups;
	const auto count = static_cast<int>(further.size());
	if (size == 0) {
		return count;
	}
	if (size < count) {
		errno = EINVAL;
		return -1;
	}
	std::copy(further.begin(), further.end(), groups);
	return count;
}

// The name of the program's user (the module userenv, from etc/passwd)
extern "C" int getlogin_r(char *name, const size_t size)	// <unistd.h> declares it only with _POSIX_THREAD_SAFE_FUNCTIONS
{
	constexpr std::uint32_t (*USER_TEXT)(std::uint32_t, userenv::UserText, std::span<char>) = userenv::user_text;
	if (USER_TEXT == nullptr) {
		return ENXIO;
	}
	const auto length = userenv::user_text(getuid(), userenv::UserText::NAME, {name, size});
	if (length == userenv::FAILED) {
		return ENXIO;
	}
	if (length >= size) {
		return ERANGE;
	}
	name[length] = '\0';
	return 0;
}

char *getlogin()
{
	static std::string name;
	int error = ERANGE;
	for (std::size_t size = 32; error == ERANGE; size *= 2) {
		name.resize(size);
		error = getlogin_r(name.data(), name.size());
	}
	if (error != 0) {
		errno = error;
		return nullptr;
	}
	return name.data();
}

// exec isn't there yet (programs are started with qos::runtime::run, a
// separate one): ENOSYS
int execve(const char *, char *const[], char *const[])
{
	errno = ENOSYS;
	return -1;
}

// Only to the program itself (raise); another program: ENOSYS
// Another program (pid: its number) only as far as the system call END
// goes: any signal ends it and the programs started from it, at their next
// call into the kernel (exit code 128 + 9), if this program started it or
// one of the programs it was started from (else EPERM); 0 only asks
// whether it runs. Process groups (pid 0 or below): ENOSYS.
int kill(const pid_t pid, const int number)
{
	if (pid == getpid()) {
		return number == 0 ? 0 : raise(number);
	}
	if (pid <= 0) {
		errno = ENOSYS;
		return -1;
	}
	const auto program = static_cast<std::uint32_t>(pid);
	if (number == 0) {
		if (qos::runtime::status(program).status != qos::run::Status::RUNNING) {
			errno = ESRCH;
			return -1;
		}
		return 0;
	}
	switch (qos::runtime::end(program)) {
	case qos::run::EndResult::ENDING: return 0;
	case qos::run::EndResult::NO_PROGRAM: errno = ESRCH; return -1;
	default: errno = EPERM; return -1;
	}
}

int setpgid(pid_t, pid_t)
{
	errno = ENOSYS;
	return -1;
}

int setreuid(uid_t, uid_t)
{
	errno = EPERM;
	return -1;
}

int setregid(gid_t, gid_t)
{
	errno = EPERM;
	return -1;
}

// Signals only come from raise, on the program's own stack
int sigaltstack(const stack_t *, stack_t *)
{
	errno = ENOSYS;
	return -1;
}

// No parent a program can know of, no process groups or sessions; its user
// is given at its start: becoming who it is already succeeds, anything else
// is EPERM; one priority (0)
pid_t getppid()
{
	return static_cast<pid_t>(qos::runtime::parent());
}

// No process groups: each program is a group of its own
pid_t getpgrp()
{
	return getpid();
}

pid_t getpgid(const pid_t pid)
{
	if (pid != 0 && pid != getpid()) {
		errno = ESRCH;
		return -1;
	}
	return getpid();
}

pid_t setsid()
{
	errno = EPERM;
	return -1;
}

int setuid(const uid_t user)
{
	if (user != getuid()) {
		errno = EPERM;
		return -1;
	}
	return 0;
}

int setgid(const gid_t group)
{
	if (group != getgid()) {
		errno = EPERM;
		return -1;
	}
	return 0;
}

int setgroups(int, const gid_t *)
{
	errno = EPERM;
	return -1;
}

// The groups of a user: as setgroups (glibc's goes through it)
int initgroups(const char *, gid_t)
{
	errno = EPERM;
	return -1;
}

int getpriority(int, id_t)
{
	errno = 0;
	return 0;
}

int setpriority(int, id_t, const int priority)
{
	if (priority != 0) {
		errno = EPERM;
		return -1;
	}
	return 0;
}

// The time the program has run (times(): all of it its own, none the
// system's); the rest of struct rusage QOS doesn't count
int getrusage(const int who, struct rusage *usage)
{
	if (who != RUSAGE_SELF && who != RUSAGE_CHILDREN) {
		errno = EINVAL;
		return -1;
	}
	*usage = {};
	if (who == RUSAGE_SELF) {
		struct tms used;
		static_cast<void>(times(&used));
		usage->ru_utime.tv_sec = used.tms_utime / CLOCKS_PER_SEC;
		usage->ru_utime.tv_usec = static_cast<suseconds_t>(used.tms_utime % CLOCKS_PER_SEC
			* (1000000 / CLOCKS_PER_SEC));
	}
	return 0;
}
