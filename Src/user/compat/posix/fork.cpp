// fork (a copy of the program: qos::runtime::copy) and waiting for such
// copies: waitpid, wait, wait3. A file of its own: only programs that fork
// link it.
//
// What a copy shares with its original is what QKernel and the modules
// keep: the standard streams with their positions, the environment and
// working directory (QOS's environment group), and /tmp. Descriptors come
// along in its memory, but each has its own position from then on; sockets
// don't work in it, and a pipe is the copy's own. Not from a program with
// threads (ENOTSUP), and at most RLIMIT_NPROC programs of one family
// (EAGAIN).
#include <errno.h>
#include <sched.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "console.h"
#include "qos/runtime/programs.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace qos::posix::fork::detail {

std::vector<std::uint32_t> children;	// not waited for yet

constexpr std::uint32_t REST_MICROSECONDS = 500;	// between two looks at them

int error_of(const run::Result result)
{
	switch (result) {
	case run::Result::OVER_LIMIT:
	case run::Result::NO_CORE:
	case run::Result::LIST_FULL: return EAGAIN;
	case run::Result::NO_MEMORY: return ENOMEM;
	default: return ENOTSUP;	// threads
	}
}

// An exit code as waitpid gives it. QKernel ends a program with 128 + the
// signal a Unix would send; an exit with one of those codes looks the same.
int status_of(const std::uint32_t exit_code)
{
	constexpr std::uint32_t ENDED_BY = 128;
	constexpr std::uint32_t SIGNALS[] = {4, 8, 9, 11, 13, 31};	// ILL, FPE, KILL, SEGV, SYS (qos/kernel/usermode.h); PIPE (stream.cpp)
	const auto signal = exit_code - ENDED_BY;
	return std::ranges::contains(SIGNALS, signal) ? static_cast<int>(signal) : static_cast<int>((exit_code & 0xFF) << 8);
}

} // namespace qos::posix::fork::detail

pid_t fork()
{
	namespace detail = qos::posix::fork::detail;
	qos::posix::console::flush();
	const auto copy = qos::runtime::copy(qos::run::Sharing::ALLOWED);
	if (!copy) {
		errno = detail::error_of(copy.error());
		return -1;
	}
	if (*copy == 0) {
		detail::children.clear();	// the original's
	} else {
		detail::children.push_back(*copy);
	}
	return static_cast<pid_t>(*copy);
}

// pid: one copy, or any (-1, and 0: there are no process groups)
pid_t waitpid(const pid_t pid, int *status, const int options)
{
	namespace detail = qos::posix::fork::detail;
	if ((options & ~(WNOHANG | WUNTRACED)) != 0) {
		errno = EINVAL;
		return -1;
	}
	for (;;) {
		bool is_any = false;
		for (const auto child : detail::children) {
			if (pid > 0 && static_cast<std::uint32_t>(pid) != child) {
				continue;
			}
			is_any = true;
			const auto state = qos::runtime::status(child);
			if (state.status == qos::run::Status::RUNNING) {
				continue;
			}
			if (status != nullptr) {
				*status = detail::status_of(state.exit_code);
			}
			std::erase(detail::children, child);
			return static_cast<pid_t>(child);
		}
		if (!is_any) {
			errno = ECHILD;
			return -1;
		}
		if ((options & WNOHANG) != 0) {
			return 0;
		}
		qos::runtime::rest(detail::REST_MICROSECONDS);
	}
}

pid_t wait(int *status)
{
	return waitpid(-1, status, 0);
}

pid_t wait3(int *status, const int options, struct rusage *usage)
{
	if (usage != nullptr) {
		memset(usage, 0, sizeof(*usage));	// not counted per child
	}
	return waitpid(-1, status, options);
}
