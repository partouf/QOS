// The Linux system calls about the program and the machine (process.h)
#include "process.h"
#include "translation.h"

#include <algorithm>
#include <cerrno>
#include <ctime>
#include <iterator>
#include <sys/resource.h>
#include <unistd.h>

namespace linux_layer::process::detail {

constexpr std::uint32_t MOST_ENTROPY = 256;	// getentropy's at a time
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

std::uint32_t limit_of(const rlim_t limit)
{
	return limit >= NO_LIMIT || limit == RLIM_INFINITY ? NO_LIMIT : static_cast<std::uint32_t>(limit);
}

// Linux's number for a resource; -1 for one QOS hasn't
int resource_of(const std::uint32_t linux_resource)
{
	constexpr int RESOURCES[] = {RLIMIT_CPU, RLIMIT_FSIZE, RLIMIT_DATA, RLIMIT_STACK, RLIMIT_CORE, -1, -1, RLIMIT_NOFILE, -1, RLIMIT_AS};
	return linux_resource < std::size(RESOURCES) ? RESOURCES[linux_resource] : -1;
}

} // namespace linux_layer::process::detail

namespace linux_layer::process {

std::int32_t clock_time(const std::uint32_t clock, Time32 &into) { return detail::clock_time(clock, into); }
std::int32_t clock_time(const std::uint32_t clock, Time64 &into) { return detail::clock_time(clock, into); }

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
