// Pipes (pipe, pipe2): a descriptor kind (descriptors.h) for each end.
//
// A pipe starts within the program: its ends share a buffer of PIPE_SIZE
// bytes. That is what a program uses to wake its own event loop (libuv's
// uv_async: the loop polls the reading end, anything writes a byte). With
// one thread a read of an empty pipe or a write to a full one would wait
// forever, so both are EAGAIN whether the end is non-blocking or not.
//
// Once an end goes to another program (posix_spawn: share), the pipe is a
// stream of fs (fs::STREAMS, 64KB; at most fs::MOST_STREAMS in the whole
// system), what was in the buffer first. The other program has it as a
// standard stream, through the module channels, which counts it as an end;
// this program's own ends aren't counted there, they are known here. Now
// reading and writing wait, unless the end is non-blocking. fs learns that
// this program has no reading (or writing) end left, and no started program
// ever got one, by the stream's name going (settle).
//
// An empty pipe whose writing ends are all gone reads as its end (0), and
// writing without a reading end is EPIPE (no SIGPIPE here).
//
// A copy of the program (fork) has the ends too: before it is made every
// pipe is shared, and the ends this program has are held in fs (fs::hold),
// which counts them as ends of the stream; the copy holds them too
// (fs::inherit), so the two talk through it as through a Linux pipe.
// Closing a held end gives it back (fs::let_go), and so does the end of
// the program, however it ends: the other side then sees the end, or EPIPE.
#include "files/pipes.h"
#include "per_file.h"

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/runtime/programs.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string>
#include <string_view>

namespace qos::posix::pipes::detail {

constexpr std::size_t PIPE_SIZE = 4096;
static_assert(PIPE_SIZE <= fs::STREAM_PIECE);	// share: the buffer goes into the new stream in one piece
constexpr std::uint32_t REST_MICROSECONDS = 100;	// between two looks at a shared pipe, as channels

struct Pipe {
	bool is_used;
	bool has_reader;	// this program has that end
	bool has_writer;
	std::size_t first;	// of the bytes in it, in data (a ring)
	std::size_t count;
	char *data;	// PIPE_SIZE bytes, made with the first pipe in this record (kept for the next)
	// once shared:
	std::uint32_t number;	// its stream's: path_of; 0: not shared
	pid_t maker;		// the program that shared it, not a copy of that
	bool gave_reader;	// a started program got that end
	bool gave_writer;
	bool holds_reader;	// this program holds that end in fs (fs::hold)
	bool holds_writer;
};

// The pipes, used or free again; pipe_count of them were ever made
constinit PerFile<Pipe> pipes;
constinit std::size_t pipe_count = 0;

// Which pipe each open file of this kind is an end of
constinit PerFile<int> pipe_of;

constinit std::uint32_t last_number = 0;

Pipe &of(const descriptors::OpenFile file)
{
	return pipes[pipe_of[descriptors::index_of(file)]];
}

bool is_read_end(const descriptors::OpenFile file)
{
	return descriptors::operations_of(file) == &READ_END_OPERATIONS;
}

std::string path_of(const Pipe &pipe)
{
	return std::string{fs::STREAMS} + "/pipe" + std::to_string(pipe.maker) + '-' + std::to_string(pipe.number);
}

// From the buffer
std::size_t take(Pipe &pipe, const std::span<char> into)
{
	const auto count = std::min(into.size(), pipe.count);
	for (std::size_t i = 0; i < count; ++i) {
		into[i] = pipe.data[(pipe.first + i) % PIPE_SIZE];
	}
	pipe.first = (pipe.first + count) % PIPE_SIZE;
	pipe.count -= count;
	return count;
}

// What fs::read gives, with the programs that ended meanwhile counted out:
// channels does that at any call
std::uint32_t read_stream(const Pipe &pipe, const std::string &path, const std::span<char> into)
{
	static_cast<void>(channels::terminal_of(channels::IN));
	const auto got = fs::read(path, 0, into);
	if (got == fs::NO_SIZE) {
		return 0;
	}
	// the started writers ended, but this program can still write
	return got == 0 && !into.empty() && pipe.has_writer ? fs::NOT_YET : got;
}

ssize_t read_shared(Pipe &pipe, const std::span<char> into, const bool waits)
{
	const auto path = path_of(pipe);
	for (;;) {
		const auto got = read_stream(pipe, path, into);
		if (got != fs::NOT_YET) {
			return static_cast<ssize_t>(got);
		}
		if (!waits) {
			return descriptors::failed(EAGAIN);
		}
		qos::runtime::rest(REST_MICROSECONDS);
	}
}

ssize_t write_shared(const Pipe &pipe, const std::span<const char> from, const bool waits)
{
	const auto path = path_of(pipe);
	std::size_t done = 0;
	while (done < from.size()) {
		static_cast<void>(channels::terminal_of(channels::IN));	// counts out who ended
		const auto written = fs::write(path, 0, from.subspan(done));
		if (written == fs::NO_SIZE) {
			return done != 0 ? static_cast<ssize_t>(done) : descriptors::failed(EPIPE);
		}
		if (written != fs::NOT_YET) {
			done += written;
		} else if (waits) {
			qos::runtime::rest(REST_MICROSECONDS);
		} else {
			return done != 0 ? static_cast<ssize_t>(done) : descriptors::failed(EAGAIN);
		}
	}
	return static_cast<ssize_t>(done);
}

ssize_t pipe_read(const descriptors::OpenFile file, const std::span<char> into)
{
	auto &pipe = of(file);
	if (into.empty()) {
		return 0;
	}
	if (pipe.count != 0) {
		return static_cast<ssize_t>(take(pipe, into));
	}
	if (pipe.number != 0) {
		return read_shared(pipe, into, !descriptors::is_nonblocking(file));
	}
	return pipe.has_writer ? descriptors::failed(EAGAIN) : 0;
}

ssize_t pipe_write(const descriptors::OpenFile file, const std::span<const char> from)
{
	auto &pipe = of(file);
	if (pipe.number != 0) {
		return write_shared(pipe, from, !descriptors::is_nonblocking(file));
	}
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

// The stream's name goes when nobody can come to read, or to write, any
// more: fs then tells the programs at the other end
void settle(const Pipe &pipe)
{
	const bool is_still_needed = (pipe.has_reader || pipe.gave_reader) && (pipe.has_writer || pipe.gave_writer)
		&& (pipe.has_reader || pipe.has_writer);
	if (pipe.number != 0 && !is_still_needed && pipe.maker == getpid()) {
		fs::remove(path_of(pipe));	// the second time: there is nothing to remove
	}
}

// The end gone; the pipe free once both are
int pipe_close(const descriptors::OpenFile file)
{
	auto &pipe = of(file);
	const bool is_reader = is_read_end(file);
	auto &holds = is_reader ? pipe.holds_reader : pipe.holds_writer;
	if (holds) {
		fs::let_go(path_of(pipe), static_cast<std::uint32_t>(is_reader ? fs::StreamEnd::READER : fs::StreamEnd::WRITER));
		holds = false;
	}
	(is_reader ? pipe.has_reader : pipe.has_writer) = false;
	settle(pipe);
	if (!pipe.has_reader && !pipe.has_writer) {
		pipe.is_used = false;
	}
	return 0;
}

int pipe_status(descriptors::OpenFile, struct stat *status)
{
	*status = {};
	status->st_mode = S_IFIFO | S_IRUSR | S_IWUSR;
	status->st_blksize = PIPE_SIZE;
	return 0;
}

// Whether there is something, or the end, is asked by reading into the
// buffer, but only once fs says the stream is empty: a program started
// with this end may be the one to read what is in it
short shared_read_readiness(Pipe &pipe, const short events)
{
	const auto path = path_of(pipe);
	fs::Entry entry;
	if (pipe.count != 0 || (fs::status(path, entry) && entry.size != 0)) {
		return static_cast<short>(events & POLLIN);
	}
	pipe.first = 0;
	const auto got = read_stream(pipe, path, std::span{pipe.data, PIPE_SIZE});
	if (got == fs::NOT_YET) {
		return 0;
	}
	pipe.count = got;
	return static_cast<short>(got != 0 ? events & POLLIN : POLLHUP);
}

short shared_write_readiness(const Pipe &pipe, const short events)
{
	const auto path = path_of(pipe);
	static_cast<void>(channels::terminal_of(channels::IN));	// counts out who ended
	fs::Entry entry;
	const std::span<const char> nothing{pipe.data, 0};	// a module call takes no null pointer
	if (fs::write(path, 0, nothing) == fs::NO_SIZE || !fs::status(path, entry)) {
		return POLLERR;
	}
	return static_cast<short>(fs::STREAM_SIZE - entry.size >= fs::STREAM_PIECE ? events & POLLOUT : 0);
}

short pipe_readiness(const descriptors::OpenFile file, const short events)
{
	auto &pipe = of(file);
	if (pipe.number != 0) {
		return is_read_end(file) ? shared_read_readiness(pipe, events) : shared_write_readiness(pipe, events);
	}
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

// The stream the pipe goes through from now on (made now, with what was in
// its buffer first); empty if there is no room for another
std::string share_pipe(Pipe &pipe)
{
	if (pipe.number != 0) {
		return path_of(pipe);
	}
	pipe.number = ++last_number;
	pipe.maker = getpid();
	pipe.gave_reader = false;
	pipe.gave_writer = false;
	auto path = path_of(pipe);
	if (!fs::create(path)) {
		pipe.number = 0;
		return {};
	}
	char waiting[PIPE_SIZE];
	const auto count = take(pipe, waiting);
	if (count != 0) {
		fs::write(path, 0, std::span<const char>{waiting, count});	// empty until now: all of it fits
	}
	return path;
}

// Before a copy: an end this program has, held in fs (once); one it closed
// and never gave away, told to fs as gone (held and given back: fs then
// knows that end had one), so the other side sees the end there too.
// False if fs has no room for the hold.
bool hold_end(const Pipe &pipe, const std::string &path, const fs::StreamEnd end, const bool has, const bool gave,
	bool &holds)
{
	const auto number = static_cast<std::uint32_t>(end);
	if (has && !holds) {
		holds = fs::hold(path, number);
		return holds;
	}
	if (!has && !gave && pipe.maker == getpid() && fs::hold(path, number)) {
		fs::let_go(path, number);
	}
	return true;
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
	.wait_on = nullptr,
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
	.wait_on = nullptr,
};

std::string share(const descriptors::OpenFile file)
{
	return detail::share_pipe(detail::of(file));
}

bool prepare_for_copy()
{
	for (std::size_t i = 0; i < detail::pipe_count; ++i) {
		auto &pipe = detail::pipes[i];
		if (!pipe.is_used) {
			continue;
		}
		if (pipe.number == 0 && detail::share_pipe(pipe).empty()) {
			return false;
		}
		const auto path = detail::path_of(pipe);
		if (!detail::hold_end(pipe, path, fs::StreamEnd::READER, pipe.has_reader, pipe.gave_reader, pipe.holds_reader)
			|| !detail::hold_end(pipe, path, fs::StreamEnd::WRITER, pipe.has_writer, pipe.gave_writer, pipe.holds_writer)) {
			return false;
		}
	}
	return true;
}

void shared(const descriptors::OpenFile file, const bool was_given)
{
	auto &pipe = detail::of(file);
	if (was_given) {
		(detail::is_read_end(file) ? pipe.gave_reader : pipe.gave_writer) = true;
	}
	detail::settle(pipe);
}

} // namespace qos::posix::pipes

int pipe2(int fds[2], const int flags)
{
	namespace detail = qos::posix::pipes::detail;
	namespace descriptors = qos::posix::descriptors;
	if ((flags & ~(O_NONBLOCK | O_CLOEXEC)) != 0) {
		return descriptors::failed(EINVAL);
	}
	std::size_t index = 0;
	while (index < detail::pipe_count && detail::pipes[index].is_used) {
		++index;
	}
	auto *const free = detail::pipes.at(index);
	if (free == nullptr || (free->data == nullptr && (free->data = new (std::nothrow) char[detail::PIPE_SIZE]) == nullptr)) {
		return descriptors::failed(ENFILE);
	}
	detail::pipe_count = std::max(detail::pipe_count, index + 1);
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
	free->number = 0;
	free->holds_reader = false;
	free->holds_writer = false;
	detail::pipe_of[descriptors::index_of(descriptors::open_file_of(read_end))] = static_cast<int>(index);
	detail::pipe_of[descriptors::index_of(descriptors::open_file_of(write_end))] = static_cast<int>(index);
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
