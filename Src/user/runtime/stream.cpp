// Streams for user programs (see qos/runtime/stream.h)
#include "qos/abi/syscall.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/paths.h"
#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/runtime/program.h"

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <string_view>

namespace qos::runtime::stream {

std::uint32_t Stream::write(const std::string_view text)
{
	return write(std::span<const char>{text.data(), text.size()});
}

bool Stream::failed() const
{
	return failed_;
}

std::uint32_t Stream::buffered() const
{
	return used_;
}

File::~File()
{
	flush();
}

bool File::is_open() const
{
	return open_;
}

std::uint32_t File::position() const
{
	return offset_ + buffered();
}

std::uint32_t Standard::channel() const
{
	return channel_;
}

std::uint32_t Stream::write(std::span<const char> data)
{
	if (buffering_ == Buffering::NONE) {
		const auto written = write_out(data);
		failed_ = failed_ || written != data.size();
		return written;
	}
	const auto total = static_cast<std::uint32_t>(data.size());
	bool newline = false;
	while (!data.empty()) {
		if (used_ == BUFFER_SIZE && !flush()) {
			return total - static_cast<std::uint32_t>(data.size());
		}
		if (used_ == 0 && data.size() >= BUFFER_SIZE) {	// no use cutting it up: each piece is a call
			const auto written = write_out(data);
			failed_ = failed_ || written != data.size();
			return total - static_cast<std::uint32_t>(data.size()) + written;
		}
		const auto part = data.size() < BUFFER_SIZE - used_ ? data.size() : BUFFER_SIZE - used_;
		for (std::uint32_t i = 0; i < part; ++i) {
			buffer_[used_++] = data[i];
			newline = newline || data[i] == '\n';
		}
		data = data.subspan(part);
	}
	if (buffering_ == Buffering::LINE && newline) {
		flush();
	}
	return total;
}

std::uint32_t Stream::read(const std::span<char> data)
{
	flush();
	return read_in(data);
}

bool Stream::flush()
{
	if (used_ == 0) {
		return true;
	}
	const auto written = write_out(std::span<const char>{buffer_, used_});
	const bool all = written == used_;
	failed_ = failed_ || !all;
	used_ = 0;	// what didn't fit is dropped
	return all;
}

File::File(const std::string_view path, const Mode mode) : Stream{Buffering::FULL}, mode_{mode}
{
	const auto resolved = paths::fs_path(path);	// from the working directory
	if (resolved.size() > MAX_PATH) {
		return;
	}
	memcpy(path_, resolved.data(), resolved.size());
	path_length_ = static_cast<std::uint32_t>(resolved.size());
	const auto size = fs::size(std::string_view{path_, path_length_});
	open_ = size != fs::NO_SIZE;
	offset_ = open_ && mode == Mode::APPEND ? size : 0;
}

std::uint32_t File::write_out(const std::span<const char> data)
{
	if (!open_ || mode_ == Mode::READ) {
		return 0;
	}
	const auto written = fs::write(std::string_view{path_, path_length_}, offset_, data);
	if (written == fs::NO_SIZE) {
		return 0;
	}
	offset_ += written;
	return written;
}

std::uint32_t File::read_in(const std::span<char> data)
{
	if (!open_) {
		return 0;
	}
	const auto count = fs::read(std::string_view{path_, path_length_}, offset_, data);
	if (count == fs::NO_SIZE) {
		note_failure();
		return 0;
	}
	offset_ += count;
	return count;
}

// Through the module channels: whoever started the program decided where
// they lead (the screen unless redirected)
std::uint32_t Standard::write_out(const std::span<const char> data)
{
	const auto written = channels::write(static_cast<channels::Channel>(channel_), data);
	if (written == channels::BROKEN) {
		// nobody reads it any more: ends the program, unless it catches or
		// ignores the signal. Once: flushing at the exit comes here again
		static bool is_ending = false;
		if (!is_ending) {
			is_ending = true;
			raise(SIGPIPE);
			is_ending = false;
		}
		errno = EPIPE;
		return 0;
	}
	return written == qos::syscall::ERROR ? 0 : written;
}

std::uint32_t Standard::read_in(const std::span<char> data)
{
	const auto count = channels::read(static_cast<channels::Channel>(channel_), data);
	return count == qos::syscall::ERROR ? 0 : count;
}

} // namespace qos::runtime::stream

namespace qos::runtime::stream::detail {

// The standard streams are made on first use, in zeroed memory (.bss): as
// globals they would have to be in .data (their vtable pointer isn't
// zero), and that costs every program a page in its file. A program that
// never uses them has nothing to flush at exit either.
alignas(Standard) unsigned char stream_storage[channels::COUNT][sizeof(Standard)];
Standard *made_streams[channels::COUNT];

// The stream of a channel, made the first time; out is line-buffered
Standard &standard_stream(const channels::Channel channel)
{
	const auto index = static_cast<std::uint32_t>(channel);
	if (made_streams[index] == nullptr) {
		const auto buffering = channel == channels::OUT ? Stream::Buffering::LINE : Stream::Buffering::NONE;
		made_streams[index] = new (stream_storage[index]) Standard{index, buffering};
	}
	return *made_streams[index];
}

} // namespace qos::runtime::stream::detail

namespace qos::runtime::stream {

Standard &in()
{
	return detail::standard_stream(channels::IN);
}

Standard &out()
{
	return detail::standard_stream(channels::OUT);
}

Standard &err()
{
	return detail::standard_stream(channels::ERR);
}

} // namespace qos::runtime::stream

// Called by _exit (Src/user/compat/posix/process.cpp), after the C library has
// flushed its files, so nothing buffered is lost; only the streams that
// were used
void qos::runtime::detail::flush_streams()
{
	for (auto *stream : qos::runtime::stream::detail::made_streams) {
		if (stream != nullptr) {
			stream->flush();
		}
	}
}
