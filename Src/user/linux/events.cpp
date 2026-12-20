// The Linux system calls for epoll and eventfd (events.h)
#include "events.h"
#include "files.h"
#include "translation.h"

#include <sys/epoll.h>
#include <sys/eventfd.h>

#include <cerrno>
#include <fcntl.h>

namespace linux_layer::events::detail {

// Linux's values of the flags (EPOLL_CLOEXEC and EFD_CLOEXEC are O_CLOEXEC's,
// EFD_NONBLOCK O_NONBLOCK's): QOS's C library has others
constexpr std::uint32_t CLOSE_ON_EXEC = 0x80000;
constexpr std::uint32_t NONBLOCKING = 0x800;
constexpr std::uint32_t SEMAPHORE = 1;

// After a new descriptor: close-on-exec as bin/linux keeps it (fcntl F_SETFD)
std::int32_t marked(const int descriptor, const std::uint32_t flags)
{
	if (descriptor < 0) {
		return -translation::linux_error(errno);
	}
	if ((flags & CLOSE_ON_EXEC) != 0) {
		static_cast<void>(files::control(static_cast<std::uint32_t>(descriptor), F_SETFD, FD_CLOEXEC));
	}
	return descriptor;
}

} // namespace linux_layer::events::detail

namespace linux_layer::events {

std::int32_t create_epoll(const std::uint32_t flags)
{
	if ((flags & ~detail::CLOSE_ON_EXEC) != 0) {
		return -EINVAL;
	}
	return detail::marked(epoll_create1(0), flags);
}

std::int32_t control_epoll(const std::int32_t epoll, const std::uint32_t operation, const std::int32_t descriptor, void *const event)
{
	// epoll_event and the operations are Linux's own (<sys/epoll.h>)
	return translation::result_of(epoll_ctl(epoll, static_cast<int>(operation), descriptor, static_cast<epoll_event *>(event)));
}

std::int32_t create_counter(const std::uint32_t initial, const std::uint32_t flags)
{
	if ((flags & ~(detail::CLOSE_ON_EXEC | detail::NONBLOCKING | detail::SEMAPHORE)) != 0) {
		return -EINVAL;
	}
	const int own = ((flags & detail::SEMAPHORE) != 0 ? EFD_SEMAPHORE : 0) | ((flags & detail::NONBLOCKING) != 0 ? EFD_NONBLOCK : 0);
	return detail::marked(eventfd(initial, own), flags);
}

} // namespace linux_layer::events
