// Streams opened by their path (see fifos.h). Reading and writing wait as a
// shared pipe's do (pipes.cpp), unless the descriptor is non-blocking.
#include "files/fifos.h"
#include "per_file.h"

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/runtime/programs.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace qos::posix::fifos::detail {

constexpr std::uint32_t REST_MICROSECONDS = 100;	// between two looks, as channels and pipes.cpp
constexpr std::size_t LOOK_AHEAD = 512;	// what a readiness question may read ahead

constexpr auto READER = static_cast<std::uint32_t>(fs::StreamEnd::READER);
constexpr auto WRITER = static_cast<std::uint32_t>(fs::StreamEnd::WRITER);

struct Fifo {
	char *path;	// its own copy
	std::size_t path_length;
	bool holds_reader;
	bool holds_writer;
	char *ahead;	// LOOK_AHEAD bytes read while asking whether there is something; made then
	std::size_t ahead_count;
};

constinit PerFile<Fifo> fifos;

Fifo &of(const descriptors::OpenFile file)
{
	return fifos[descriptors::index_of(file)];
}

std::string_view path_of(const Fifo &fifo)
{
	return {fifo.path, fifo.path_length};
}

// What fs::read gives, with the programs that ended meanwhile counted out
// (channels does that at any call); 0: no writer left, and the stream empty
std::uint32_t read_stream(const Fifo &fifo, const std::span<char> into)
{
	static_cast<void>(channels::terminal_of(channels::IN));
	const auto got = fs::read(path_of(fifo), 0, into);
	if (got == fs::NO_SIZE) {
		return 0;
	}
	return got == 0 && !into.empty() && fifo.holds_writer ? fs::NOT_YET : got;
}

std::size_t take_ahead(Fifo &fifo, const std::span<char> into)
{
	const auto count = std::min(into.size(), fifo.ahead_count);
	memcpy(into.data(), fifo.ahead, count);
	memmove(fifo.ahead, fifo.ahead + count, fifo.ahead_count - count);
	fifo.ahead_count -= count;
	return count;
}

ssize_t fifo_read(const descriptors::OpenFile file, const std::span<char> into)
{
	auto &fifo = of(file);
	if (!fifo.holds_reader) {
		return descriptors::failed(EBADF);
	}
	if (into.empty()) {
		return 0;
	}
	if (fifo.ahead_count != 0) {
		return static_cast<ssize_t>(take_ahead(fifo, into));
	}
	for (;;) {
		const auto got = read_stream(fifo, into);
		if (got != fs::NOT_YET) {
			return static_cast<ssize_t>(got);
		}
		if (descriptors::is_nonblocking(file)) {
			return descriptors::failed(EAGAIN);
		}
		qos::runtime::rest(REST_MICROSECONDS);
	}
}

ssize_t fifo_write(const descriptors::OpenFile file, const std::span<const char> from)
{
	const auto &fifo = of(file);
	if (!fifo.holds_writer) {
		return descriptors::failed(EBADF);
	}
	std::size_t done = 0;
	while (done < from.size()) {
		static_cast<void>(channels::terminal_of(channels::IN));	// counts out who ended
		const auto written = fs::write(path_of(fifo), 0, from.subspan(done));
		if (written == fs::NO_SIZE) {
			return done != 0 ? static_cast<ssize_t>(done) : descriptors::failed(EPIPE);
		}
		if (written != fs::NOT_YET) {
			done += written;
		} else if (!descriptors::is_nonblocking(file)) {
			qos::runtime::rest(REST_MICROSECONDS);
		} else {
			return done != 0 ? static_cast<ssize_t>(done) : descriptors::failed(EAGAIN);
		}
	}
	return static_cast<ssize_t>(done);
}

int fifo_close(const descriptors::OpenFile file)
{
	auto &fifo = of(file);
	if (fifo.holds_reader) {
		fs::let_go(path_of(fifo), READER);
	}
	if (fifo.holds_writer) {
		fs::let_go(path_of(fifo), WRITER);
	}
	free(fifo.path);
	free(fifo.ahead);
	fifo = {};
	return 0;
}

int fifo_status(descriptors::OpenFile, struct stat *status)
{
	*status = {};
	status->st_mode = S_IFIFO | S_IRUSR | S_IWUSR;
	status->st_blksize = fs::STREAM_PIECE;
	return 0;
}

// Whether there is something, or the end: fs's count of the bytes in it,
// and when that is 0 a read ahead, which also learns of the end
short read_readiness(Fifo &fifo, const short events)
{
	fs::Entry entry;
	if (fifo.ahead_count != 0 || (fs::status(path_of(fifo), entry) && entry.size != 0)) {
		return static_cast<short>(events & POLLIN);
	}
	if (fifo.ahead == nullptr) {
		fifo.ahead = static_cast<char *>(malloc(LOOK_AHEAD));
		if (fifo.ahead == nullptr) {
			return 0;
		}
	}
	const auto got = read_stream(fifo, std::span{fifo.ahead, LOOK_AHEAD});
	if (got == fs::NOT_YET) {
		return 0;
	}
	fifo.ahead_count = got;
	return static_cast<short>(got != 0 ? events & POLLIN : POLLHUP);
}

short write_readiness(const Fifo &fifo, const short events)
{
	static_cast<void>(channels::terminal_of(channels::IN));	// counts out who ended
	fs::Entry entry;
	const char none = 0;
	if (fs::write(path_of(fifo), 0, std::span<const char>{&none, 0}) == fs::NO_SIZE || !fs::status(path_of(fifo), entry)) {
		return POLLERR;
	}
	return static_cast<short>(fs::STREAM_SIZE - entry.size >= fs::STREAM_PIECE ? events & POLLOUT : 0);
}

short fifo_readiness(const descriptors::OpenFile file, const short events)
{
	auto &fifo = of(file);
	short ready = 0;
	if (fifo.holds_reader && (events & POLLIN) != 0) {
		ready |= read_readiness(fifo, events);
	}
	if (fifo.holds_writer && (events & POLLOUT) != 0) {
		ready |= write_readiness(fifo, events);
	}
	return ready;
}

int fifo_mode(const descriptors::OpenFile file)
{
	const auto &fifo = of(file);
	return fifo.holds_reader && fifo.holds_writer ? O_RDWR : fifo.holds_writer ? O_WRONLY : O_RDONLY;
}

} // namespace qos::posix::fifos::detail

namespace qos::posix::fifos {

constinit const descriptors::Operations OPERATIONS{
	.read = detail::fifo_read,
	.write = detail::fifo_write,
	.close = detail::fifo_close,
	.seek = nullptr,
	.status = detail::fifo_status,
	.access_mode = detail::fifo_mode,
	.readiness = detail::fifo_readiness,
	.is_terminal = nullptr,
	.wait_on = nullptr,
};

int open(const std::string_view path, const int access, const int flags)
{
	const bool reads = access == O_RDONLY || access == O_RDWR;
	const bool writes = access == O_WRONLY || access == O_RDWR;
	auto *const path_copy = static_cast<char *>(malloc(path.size()));
	if (path_copy == nullptr) {
		return descriptors::failed(ENOMEM);
	}
	memcpy(path_copy, path.data(), path.size());
	const bool holds_reader = reads && fs::hold(path, detail::READER);
	const bool holds_writer = writes && fs::hold(path, detail::WRITER);
	if (holds_reader != reads || holds_writer != writes) {
		if (holds_reader) {
			fs::let_go(path, detail::READER);
		}
		if (holds_writer) {
			fs::let_go(path, detail::WRITER);
		}
		free(path_copy);
		return descriptors::failed(ENXIO);	// not of this program's family, or fs has no room for the hold
	}
	const int fd = descriptors::allocate(OPERATIONS);
	if (fd < 0) {
		fs::let_go(path, detail::READER);
		fs::let_go(path, detail::WRITER);
		free(path_copy);
		return fd;
	}
	detail::of(descriptors::open_file_of(fd)) = {path_copy, path.size(), holds_reader, holds_writer, nullptr, 0};
	descriptors::set_nonblocking(descriptors::open_file_of(fd), (flags & O_NONBLOCK) != 0);
	return fd;
}

} // namespace qos::posix::fifos
