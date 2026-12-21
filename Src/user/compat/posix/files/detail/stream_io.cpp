// Streams of fs by their path (see stream_io.h)
#include "files/detail/stream_io.h"
#include "descriptors.h"

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/runtime/programs.h"

#include <errno.h>
#include <poll.h>

namespace qos::posix::stream_io::detail {

constexpr std::uint32_t REST_MICROSECONDS = 100;	// between two looks, as channels

// channels counts out the programs that ended at any call
void count_out_ended()
{
	static_cast<void>(channels::terminal_of(channels::IN));
}

} // namespace qos::posix::stream_io::detail

namespace qos::posix::stream_io {

std::uint32_t read_once(const std::string_view path, const std::span<char> into, const bool has_writer)
{
	detail::count_out_ended();
	const auto got = fs::read(path, 0, into);
	if (got == fs::NO_SIZE) {
		return 0;
	}
	// the other writers ended, but this program can still write
	return got == 0 && !into.empty() && has_writer ? fs::NOT_YET : got;
}

ssize_t read(const std::string_view path, const std::span<char> into, const bool has_writer, const bool waits)
{
	for (;;) {
		const auto got = read_once(path, into, has_writer);
		if (got != fs::NOT_YET) {
			return static_cast<ssize_t>(got);
		}
		if (!waits) {
			return descriptors::failed(EAGAIN);
		}
		qos::runtime::rest(detail::REST_MICROSECONDS);
	}
}

ssize_t write(const std::string_view path, const std::span<const char> from, const bool waits)
{
	std::size_t done = 0;
	while (done < from.size()) {
		detail::count_out_ended();
		const auto written = fs::write(path, 0, from.subspan(done));
		if (written == fs::NO_SIZE) {
			return done != 0 ? static_cast<ssize_t>(done) : descriptors::failed(EPIPE);
		}
		if (written != fs::NOT_YET) {
			done += written;
		} else if (waits) {
			qos::runtime::rest(detail::REST_MICROSECONDS);
		} else {
			return done != 0 ? static_cast<ssize_t>(done) : descriptors::failed(EAGAIN);
		}
	}
	return static_cast<ssize_t>(done);
}

// Asked by reading ahead only once fs says the stream is empty: another
// program at this end may be the one to read what is in it
short read_readiness(const std::string_view path, const std::span<char> ahead, std::size_t &ahead_count,
	const bool has_writer, const short events)
{
	fs::Entry entry;
	if (ahead_count != 0 || (fs::status(path, entry) && entry.size != 0)) {
		return static_cast<short>(events & POLLIN);
	}
	const auto got = read_once(path, ahead, has_writer);
	if (got == fs::NOT_YET) {
		return 0;
	}
	ahead_count = got;
	return static_cast<short>(got != 0 ? events & POLLIN : POLLHUP);
}

short write_readiness(const std::string_view path, const short events)
{
	detail::count_out_ended();
	fs::Entry entry;
	const char none = 0;	// a module call takes no null pointer
	if (fs::write(path, 0, std::span<const char>{&none, 0}) == fs::NO_SIZE || !fs::status(path, entry)) {
		return POLLERR;
	}
	return static_cast<short>(fs::STREAM_SIZE - entry.size >= fs::STREAM_PIECE ? events & POLLOUT : 0);
}

} // namespace qos::posix::stream_io
