// The descriptor table (see descriptors.h) and the calls that only
// dispatch on it: read, write, close, lseek, isatty, fstat, fcntl.
#include "descriptors.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <unistd.h>

#include "files.h"
#include "qos/abi/limits.h"

#include <span>

namespace qos::posix::descriptors::detail {

static_assert(qos::limits::DEFAULTS.open_files.current == OPEN_MAX);

struct Entry {
	const Operations *operations;	// nullptr: free
	bool is_nonblocking;
};

constinit Entry entries[OPEN_MAX] = {
	{&qos::posix::files::STANDARD_OPERATIONS, false},
	{&qos::posix::files::STANDARD_OPERATIONS, false},
	{&qos::posix::files::STANDARD_OPERATIONS, false},
};

bool is_valid(const int fd)
{
	return fd >= 0 && fd < OPEN_MAX;
}

} // namespace qos::posix::descriptors::detail

namespace qos::posix::descriptors {

int failed(const int error)
{
	errno = error;
	return -1;
}

int allocate(const Operations &operations)
{
	namespace detail = qos::posix::descriptors::detail;
	for (int fd = STANDARD_COUNT; fd < OPEN_MAX; ++fd) {
		if (detail::entries[fd].operations == nullptr) {
			detail::entries[fd] = {&operations, false};
			return fd;
		}
	}
	return failed(EMFILE);
}

void release(const int fd)
{
	namespace detail = qos::posix::descriptors::detail;
	if (fd >= STANDARD_COUNT && fd < OPEN_MAX) {
		detail::entries[fd] = {};
	}
}

const Operations *operations_of(const int fd)
{
	namespace detail = qos::posix::descriptors::detail;
	return detail::is_valid(fd) ? detail::entries[fd].operations : nullptr;
}

bool is_nonblocking(const int fd)
{
	namespace detail = qos::posix::descriptors::detail;
	return detail::is_valid(fd) && detail::entries[fd].is_nonblocking;
}

void set_nonblocking(const int fd, const bool is_nonblocking)
{
	namespace detail = qos::posix::descriptors::detail;
	if (detail::is_valid(fd)) {
		detail::entries[fd].is_nonblocking = is_nonblocking;
	}
}

} // namespace qos::posix::descriptors

ssize_t read(const int fd, void *data, const size_t count)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	return operations->read(fd, std::span<char>{static_cast<char *>(data), count});
}

ssize_t write(const int fd, const void *data, const size_t count)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	return operations->write(fd, std::span<const char>{static_cast<const char *>(data), count});
}

int close(const int fd)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	const int result = operations->close(fd);
	descriptors::release(fd);	// also when closing failed, as on Linux
	return result;
}

off_t lseek(const int fd, const off_t offset, const int whence)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	if (operations->seek == nullptr) {
		return descriptors::failed(ESPIPE);
	}
	return operations->seek(fd, offset, whence);
}

int isatty(const int fd)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations == nullptr || !operations->is_terminal) {
		descriptors::failed(operations == nullptr ? EBADF : ENOTTY);
		return 0;
	}
	return 1;
}

int fstat(const int fd, struct stat *status)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	if (status == nullptr) {
		return descriptors::failed(EFAULT);
	}
	return operations->status(fd, status);
}

// F_GETFL / F_SETFL (O_NONBLOCK kept: sockets honour it, files and the
// standard streams never block anyway; O_APPEND can't be changed) and
// F_GETFD / F_SETFD (no exec, so FD_CLOEXEC is accepted and ignored)
int fcntl(const int fd, const int request, ...)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	switch (request) {
	case F_GETFL:
		return operations->access_mode(fd) | (descriptors::is_nonblocking(fd) ? O_NONBLOCK : 0);
	case F_SETFL: {
		va_list arguments;
		va_start(arguments, request);
		const int flags = va_arg(arguments, int);
		va_end(arguments);
		descriptors::set_nonblocking(fd, (flags & O_NONBLOCK) != 0);
		return 0;
	}
	case F_GETFD:
	case F_SETFD:
		return 0;
	default:
		return descriptors::failed(EINVAL);
	}
}
