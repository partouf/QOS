// The Linux system calls about the program and the machine (process.h)
#include "process.h"
#include "memory.h"
#include "translation.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <ctime>
#include <iterator>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <unistd.h>

namespace linux_layer::process::detail {

constexpr std::uint32_t MOST_ENTROPY = 256;	// getentropy's at a time
constexpr std::uint32_t SIGNALS = 64;
constexpr std::uint32_t DEFAULT = 0;	// SIG_DFL
constexpr std::uint32_t IGNORE = 1;	// SIG_IGN
SignalAction actions[SIGNALS];	// [signal - 1]
using Handler = void [[gnu::cdecl, gnu::regparm(0)]] (int signal, void *information, void *context);

constexpr std::uint32_t NO_LIMIT = 0xFFFFFFFF;	// Linux's RLIM_INFINITY

template <typename Time>
std::int32_t clock_time(const std::uint32_t linux_clock, Time &into)
{
	clockid_t clock;
	if (!translation::clock(linux_clock, clock)) {
		return -EINVAL;
	}
	timespec now;
	if (clock_gettime(clock, &now) != 0) {
		return -translation::linux_error(errno);
	}
	into.seconds = now.tv_sec;
	into.nanoseconds = now.tv_nsec;
	return 0;
}

template <typename Time>
std::int32_t sleep(const std::uint32_t linux_clock, const std::uint32_t flags, const Time &wanted)
{
	constexpr std::uint32_t ABSOLUTE = 1;	// TIMER_ABSTIME
	constexpr std::int64_t SECOND = 1000000000;
	clockid_t clock;
	if (!translation::clock(linux_clock, clock) || wanted.nanoseconds < 0 || wanted.nanoseconds >= SECOND || wanted.seconds < 0) {
		return -EINVAL;
	}
	auto left = wanted.seconds * SECOND + wanted.nanoseconds;
	if ((flags & ABSOLUTE) != 0) {
		timespec now;
		clock_gettime(clock, &now);
		left -= now.tv_sec * SECOND + now.tv_nsec;
	}
	if (left <= 0) {
		return 0;
	}
	const timespec time{.tv_sec = static_cast<time_t>(left / SECOND), .tv_nsec = static_cast<long>(left % SECOND)};
	return translation::result_of(nanosleep(&time, nullptr));
}

std::uint32_t limit_of(const rlim_t limit)
{
	return limit >= NO_LIMIT || limit == RLIM_INFINITY ? NO_LIMIT : static_cast<std::uint32_t>(limit);
}

// Linux's number for a resource; -1 for one QOS hasn't
int resource_of(const std::uint32_t linux_resource)
{
	constexpr int RESOURCES[] = {RLIMIT_CPU, RLIMIT_FSIZE, RLIMIT_DATA, RLIMIT_STACK, RLIMIT_CORE, -1, RLIMIT_NPROC, RLIMIT_NOFILE, -1, RLIMIT_AS};
	return linux_resource < std::size(RESOURCES) ? RESOURCES[linux_resource] : -1;
}

} // namespace linux_layer::process::detail

namespace linux_layer::process {

std::int32_t clock_time(const std::uint32_t clock, Time32 &into) { return detail::clock_time(clock, into); }
std::int32_t clock_time(const std::uint32_t clock, Time64 &into) { return detail::clock_time(clock, into); }

std::int32_t sleep(const std::uint32_t clock, const std::uint32_t flags, const Time32 &wanted)
{
	return detail::sleep(clock, flags, Time64{wanted.seconds, wanted.nanoseconds});
}
std::int32_t sleep(const std::uint32_t clock, const std::uint32_t flags, const Time64 &wanted)
{
	return detail::sleep(clock, flags, wanted);
}

std::int32_t time_of_day(Time32 *into)
{
	constexpr std::uint32_t REALTIME = 0;
	if (into == nullptr) {
		return 0;
	}
	const auto result = detail::clock_time(REALTIME, *into);
	into->nanoseconds /= 1000;
	return result;
}

std::int32_t usage(const std::int32_t whose, Usage *const into)
{
	struct rusage own;
	if (getrusage(whose, &own) != 0) {
		return -translation::linux_error(errno);
	}
	static_assert(sizeof(Usage) == 72);
	*into = Usage{};
	into->seconds = static_cast<std::int32_t>(own.ru_utime.tv_sec);
	into->microseconds = static_cast<std::int32_t>(own.ru_utime.tv_usec);
	return 0;
}

std::int32_t signal_action(const std::uint32_t signal, const SignalAction *const action, SignalAction *const before)
{
	constexpr std::uint32_t KILL = 9;
	constexpr std::uint32_t STOP = 19;
	if (signal == 0 || signal > detail::SIGNALS || (action != nullptr && (signal == KILL || signal == STOP))) {
		return -EINVAL;
	}
	auto &own = detail::actions[signal - 1];
	const auto was = own;	// action and before may be the same place
	if (action != nullptr) {
		own = *action;
	}
	if (before != nullptr) {
		*before = was;
	}
	return 0;
}

Delivered deliver(const std::uint32_t signal)
{
	constexpr std::uint32_t ONCE = 0x80000000;	// SA_RESETHAND
	auto &action = detail::actions[signal - 1];
	const auto handler = action.handler;
	if (handler <= detail::IGNORE) {
		return handler == detail::IGNORE ? Delivered::IS_IGNORED : Delivered::BY_DEFAULT;
	}
	if ((action.flags & ONCE) != 0) {
		action.handler = detail::DEFAULT;
	}
	// Linux's siginfo_t and ucontext_t, for a handler with SA_SIGINFO: only
	// the signal's number is in them
	alignas(16) std::uint32_t information[32] = {signal};
	alignas(16) std::uint32_t context[256] = {};
	memory::leave_to_program();	// the handler is the program's code
	reinterpret_cast<detail::Handler *>(handler)(static_cast<int>(signal), information, context);
	memory::enter_own();
	return Delivered::IS_HANDLED;
}

void forget_handlers()
{
	for (auto &action : detail::actions) {
		action = {.handler = action.handler == detail::IGNORE ? detail::IGNORE : detail::DEFAULT, .flags = 0, .restorer = 0, .mask = {}};
	}
}

std::int32_t system_name(SystemName &into)
{
	utsname own;
	if (uname(&own) != 0) {
		return -translation::linux_error(errno);
	}
	// Linux's name and a version of it: programs look whether theirs is new
	// enough. That it is QOS stands in the version.
	into = SystemName{.system = "Linux", .node = {}, .release = "6.1.0-qos", .version = {}, .machine = "i686", .domain = "(none)"};
	std::snprintf(into.node, sizeof(into.node), "%s", own.nodename);
	std::snprintf(into.version, sizeof(into.version), "bin/linux on %s %s", own.sysname, own.release);
	return 0;
}

std::int32_t control(const std::uint32_t option)
{
	constexpr std::uint32_t SET_NAME = 15;
	return option == SET_NAME ? 0 : -EINVAL;
}

std::int32_t random(void *into, const std::uint32_t length)
{
	for (std::uint32_t done = 0; done < length;) {
		const auto part = std::min(length - done, detail::MOST_ENTROPY);
		if (getentropy(static_cast<char *>(into) + done, part) != 0) {
			return -translation::linux_error(errno);
		}
		done += part;
	}
	return static_cast<std::int32_t>(length);
}

std::int32_t limit(const std::uint32_t resource, Limit &into)
{
	const int own = detail::resource_of(resource);
	rlimit limit;
	if (own == -1 || getrlimit(own, &limit) != 0) {
		return -EINVAL;
	}
	into = Limit{detail::limit_of(limit.rlim_cur), detail::limit_of(limit.rlim_max)};
	return 0;
}

} // namespace linux_layer::process
