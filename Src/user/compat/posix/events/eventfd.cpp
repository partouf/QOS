// eventfd (<sys/eventfd.h>): a kind of descriptor that is a counter, read
// and written 8 bytes at a time, readable while it isn't 0 (poll, epoll)
#include <sys/eventfd.h>

#include "descriptors.h"

#include <errno.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstring>
#include <span>

namespace qos::posix::eventfd::detail {

namespace descriptors = qos::posix::descriptors;

constexpr std::uint64_t MOST = 0xFFFFFFFFFFFFFFFE;	// the count's largest value (Linux's)

struct Counter {
	std::uint64_t count;
	bool is_semaphore;	// EFD_SEMAPHORE: a read takes 1
};
constinit Counter counters[descriptors::DESCRIPTOR_COUNT] = {};

Counter &of(const descriptors::OpenFile file)
{
	return counters[descriptors::index_of(file)];
}

ssize_t counter_read(const descriptors::OpenFile file, const std::span<char> into)
{
	auto &counter = of(file);
	if (into.size() < sizeof(std::uint64_t)) {
		return descriptors::failed(EINVAL);
	}
	if (counter.count == 0) {
		return descriptors::failed(EAGAIN);	// also blocking: <sys/eventfd.h>
	}
	const std::uint64_t value = counter.is_semaphore ? 1 : counter.count;
	counter.count -= value;
	memcpy(into.data(), &value, sizeof(value));
	return sizeof(value);
}

ssize_t counter_write(const descriptors::OpenFile file, const std::span<const char> from)
{
	auto &counter = of(file);
	std::uint64_t value = 0;
	if (from.size() < sizeof(value)) {
		return descriptors::failed(EINVAL);
	}
	memcpy(&value, from.data(), sizeof(value));
	if (value > MOST) {
		return descriptors::failed(EINVAL);
	}
	if (value > MOST - counter.count) {
		return descriptors::failed(EAGAIN);
	}
	counter.count += value;
	return sizeof(value);
}

int counter_close(descriptors::OpenFile)
{
	return 0;
}

int counter_status(descriptors::OpenFile, struct stat *status)
{
	memset(status, 0, sizeof(*status));
	status->st_mode = S_IRUSR | S_IWUSR;	// no file type: Linux's anonymous inode
	return 0;
}

short counter_readiness(const descriptors::OpenFile file, const short events)
{
	const auto &counter = of(file);
	return static_cast<short>(((events & POLLIN) != 0 && counter.count != 0 ? POLLIN : 0)
		| ((events & POLLOUT) != 0 && counter.count < MOST ? POLLOUT : 0));
}

constinit const descriptors::Operations OPERATIONS{
	.read = counter_read,
	.write = counter_write,
	.close = counter_close,
	.seek = nullptr,
	.status = counter_status,
	.access_mode = [](descriptors::OpenFile) { return O_RDWR; },
	.readiness = counter_readiness,
	.is_terminal = nullptr,
	.wait_on = nullptr,	// a write in this program: poll asks again after a rest
};

} // namespace qos::posix::eventfd::detail

int eventfd(const unsigned int initval, const int flags)
{
	namespace detail = qos::posix::eventfd::detail;
	namespace descriptors = qos::posix::descriptors;
	if ((flags & ~(EFD_SEMAPHORE | EFD_CLOEXEC | EFD_NONBLOCK)) != 0) {
		return descriptors::failed(EINVAL);
	}
	const int fd = descriptors::allocate(detail::OPERATIONS);
	if (fd < 0) {
		return -1;
	}
	const auto file = descriptors::open_file_of(fd);
	detail::of(file) = {initval, (flags & EFD_SEMAPHORE) != 0};
	descriptors::set_nonblocking(file, (flags & EFD_NONBLOCK) != 0);
	return fd;
}

int eventfd_read(const int fd, eventfd_t *const value)
{
	return read(fd, value, sizeof(*value)) == sizeof(*value) ? 0 : -1;
}

int eventfd_write(const int fd, const eventfd_t value)
{
	return write(fd, &value, sizeof(value)) == sizeof(value) ? 0 : -1;
}
