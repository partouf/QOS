// Pipes within a program (pipe, pipe2): a descriptor kind (descriptors.h)
// whose two ends share a buffer of PIPE_SIZE bytes. QOS has no pipes
// between programs (nor fork to hand an end to), so this is what a program
// uses to wake its own event loop (libuv's uv_async: the loop polls the
// reading end, anything writes a byte). With one thread a read of an empty
// pipe or a write to a full one would wait forever, so both are EAGAIN
// whether the end is non-blocking or not; an empty pipe whose writing end
// is closed reads as its end (0), and writing without a reading end is
// EPIPE (QOS sends no SIGPIPE).
#include "descriptors.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <span>

namespace qos::posix::pipes::detail {

namespace descriptors = qos::posix::descriptors;

constexpr std::size_t PIPE_SIZE = 4096;

struct Pipe {
	bool is_used;
	bool has_reader;
	bool has_writer;
	std::size_t first;	// of the bytes in it, in data (a ring)
	std::size_t count;
	char data[PIPE_SIZE];
};

// At most one pipe per two descriptors
constinit Pipe pipes[descriptors::DESCRIPTOR_COUNT / 2];

// Which pipe each open file of this kind is an end of
constinit int pipe_of[descriptors::DESCRIPTOR_COUNT];

Pipe &of(const descriptors::OpenFile file)
{
	return pipes[pipe_of[descriptors::index_of(file)]];
}

ssize_t pipe_read(const descriptors::OpenFile file, const std::span<char> into)
{
	auto &pipe = of(file);
	if (pipe.count == 0) {
		return pipe.has_writer ? descriptors::failed(EAGAIN) : 0;
	}
	const auto count = std::min(into.size(), pipe.count);
	for (std::size_t i = 0; i < count; ++i) {
		into[i] = pipe.data[(pipe.first + i) % PIPE_SIZE];
	}
	pipe.first = (pipe.first + count) % PIPE_SIZE;
	pipe.count -= count;
	return static_cast<ssize_t>(count);
}

ssize_t pipe_write(const descriptors::OpenFile file, const std::span<const char> from)
{
	auto &pipe = of(file);
	if (!pipe.has_reader) {
		return descriptors::failed(EPIPE);
	}
	const auto count = std::min(from.size(), PIPE_SIZE - pipe.count);
	if (count == 0 && !from.empty()) {
		return descriptors::failed(EAGAIN);
	}
	for (std::size_t i = 0; i < count; ++i) {
		pipe.data[(pipe.first + pipe.count + i) % PIPE_SIZE] = from[i];
	}
	pipe.count += count;
	return static_cast<ssize_t>(count);
}

int pipe_close(const descriptors::OpenFile file);

int pipe_status(descriptors::OpenFile, struct stat *status)
{
	*status = {};
	status->st_mode = S_IFIFO | S_IRUSR | S_IWUSR;
	status->st_blksize = PIPE_SIZE;
	return 0;
}

short pipe_readiness(const descriptors::OpenFile file, const short events)
{
	const auto &pipe = of(file);
	short ready = 0;
	if ((events & POLLIN) != 0 && pipe.count > 0) {
		ready |= POLLIN;
	}
	if ((events & POLLOUT) != 0 && pipe.has_reader && pipe.count < PIPE_SIZE) {
		ready |= POLLOUT;
	}
	if (!pipe.has_writer || !pipe.has_reader) {
		ready |= POLLHUP;
	}
	return ready;
}

int read_end_mode(descriptors::OpenFile)
{
	return O_RDONLY;
}

int write_end_mode(descriptors::OpenFile)
{
	return O_WRONLY;
}

} // namespace qos::posix::pipes::detail

namespace qos::posix::pipes {

constinit const descriptors::Operations READ_END_OPERATIONS{
	.read = detail::pipe_read,
	.write = [](descriptors::OpenFile, std::span<const char>) -> ssize_t { return descriptors::failed(EBADF); },
	.close = detail::pipe_close,
	.seek = nullptr,
	.status = detail::pipe_status,
	.access_mode = detail::read_end_mode,
	.readiness = detail::pipe_readiness,
	.is_terminal = nullptr,
};

constinit const descriptors::Operations WRITE_END_OPERATIONS{
	.read = [](descriptors::OpenFile, std::span<char>) -> ssize_t { return descriptors::failed(EBADF); },
	.write = detail::pipe_write,
	.close = detail::pipe_close,
	.seek = nullptr,
	.status = detail::pipe_status,
	.access_mode = detail::write_end_mode,
	.readiness = detail::pipe_readiness,
	.is_terminal = nullptr,
};

} // namespace qos::posix::pipes

namespace qos::posix::pipes::detail {

// The end gone; the pipe free once both are
int pipe_close(const descriptors::OpenFile file)
{
	auto &pipe = of(file);
	if (descriptors::operations_of(file) == &READ_END_OPERATIONS) {
		pipe.has_reader = false;
	} else {
		pipe.has_writer = false;
	}
	if (!pipe.has_reader && !pipe.has_writer) {
		pipe.is_used = false;
	}
	return 0;
}

} // namespace qos::posix::pipes::detail

int pipe2(int fds[2], const int flags)
{
	namespace detail = qos::posix::pipes::detail;
	namespace descriptors = qos::posix::descriptors;
	if ((flags & ~(O_NONBLOCK | O_CLOEXEC)) != 0) {
		return descriptors::failed(EINVAL);
	}
	const auto free = std::find_if(std::begin(detail::pipes), std::end(detail::pipes),
		[](const detail::Pipe &pipe) { return !pipe.is_used; });
	if (free == std::end(detail::pipes)) {
		return descriptors::failed(ENFILE);
	}
	const int read_end = descriptors::allocate(qos::posix::pipes::READ_END_OPERATIONS);
	if (read_end < 0) {
		return -1;
	}
	const int write_end = descriptors::allocate(qos::posix::pipes::WRITE_END_OPERATIONS);
	if (write_end < 0) {
		descriptors::release(read_end);
		return -1;
	}
	free->is_used = true;
	free->has_reader = true;
	free->has_writer = true;
	free->first = 0;
	free->count = 0;
	const int index = static_cast<int>(free - std::begin(detail::pipes));
	detail::pipe_of[descriptors::index_of(descriptors::open_file_of(read_end))] = index;
	detail::pipe_of[descriptors::index_of(descriptors::open_file_of(write_end))] = index;
	descriptors::set_nonblocking(descriptors::open_file_of(read_end), (flags & O_NONBLOCK) != 0);
	descriptors::set_nonblocking(descriptors::open_file_of(write_end), (flags & O_NONBLOCK) != 0);
	fds[0] = read_end;
	fds[1] = write_end;
	return 0;
}

int pipe(int fds[2])
{
	return pipe2(fds, 0);
}
