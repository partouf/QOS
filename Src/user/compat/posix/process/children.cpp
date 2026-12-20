// The programs this one started and may wait for (children.h): waitpid,
// wait, wait3. Waiting is asking how they are (the system call STATUS),
// resting in between. No SIGCHLD.
#include "process/children.h"
#include "threads/waiting.h"
#include "qos/runtime/programs.h"

#include <errno.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace qos::posix::children::detail {

std::vector<std::uint32_t> children;	// not waited for yet
constinit std::uint32_t lock = 0;	// children

constexpr std::uint32_t REST_MICROSECONDS = 500;	// between two looks at them

// An exit code as waitpid gives it. QKernel ends a program with 128 + the
// signal a Unix would send; an exit with one of those codes looks the same.
int status_of(const std::uint32_t exit_code)
{
	constexpr std::uint32_t ENDED_BY = 128;
	constexpr std::uint32_t SIGNALS[] = {4, 8, 9, 11, 13, 31};	// ILL, FPE, KILL, SEGV, SYS (qos/kernel/usermode.h); PIPE (stream.cpp)
	const auto signal = exit_code - ENDED_BY;
	return std::ranges::contains(SIGNALS, signal) ? static_cast<int>(signal) : static_cast<int>((exit_code & 0xFF) << 8);
}

} // namespace qos::posix::children::detail

namespace qos::posix::children {

void add(const std::uint32_t program)
{
	const waiting::Hold hold{detail::lock};
	detail::children.push_back(program);
}

void forget()
{
	detail::children.clear();
}

} // namespace qos::posix::children

// pid: one child, or any (-1, and 0: there are no process groups)
pid_t waitpid(const pid_t pid, int *status, const int options)
{
	namespace detail = qos::posix::children::detail;
	if ((options & ~(WNOHANG | WUNTRACED)) != 0) {
		errno = EINVAL;
		return -1;
	}
	for (;;) {
		bool is_any = false;
		{
			const qos::posix::waiting::Hold hold{detail::lock};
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
