// The standard streams and files as descriptor kinds (see file_kinds.h)
#include "files/detail/file_kinds.h"

#include "files/files.h"
#include "shared_memory.h"
#include "files/paths.h"
#include "terminal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <limits.h>
#include <unistd.h>

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace qos::posix::files::detail {

namespace descriptors = qos::posix::descriptors;

// Whether a standard stream leads to a terminal
bool is_terminal(const descriptors::OpenFile number)
{
	return channels::terminal_of(static_cast<channels::Channel>(number)) != channels::NOT_A_TERMINAL;
}

// The standard streams: 0 reads, 1 and 2 write; the runtime's streams stay
// when their last descriptor is closed
ssize_t standard_read(const descriptors::OpenFile number, const std::span<char> into)
{
	if (static_cast<int>(number) != 0) {
		return descriptors::failed(EBADF);
	}
	const auto timing = terminal::input_timing();
	if (!timing.canonical && timing.minimum == 0) {	// VMIN 0: at most VTIME tenths, maybe nothing
		return static_cast<ssize_t>(channels::read_within(channels::IN, into, timing.tenths * 100u));
	}
	return stream_of(number).read(into);
}

ssize_t standard_write(const descriptors::OpenFile number, const std::span<const char> from)
{
	if (static_cast<int>(number) == 0) {
		return descriptors::failed(EBADF);
	}
	errno = 0;
	// through the stream's buffer, after what printing left in it, and out at
	// once: write promises no more than what has really gone
	auto &stream = stream_of(number);
	const bool is_out = stream.write(from) == from.size() && stream.flush();
	const auto written = is_out ? from.size() : 0;
	return written > 0 || from.empty() ? static_cast<ssize_t>(written) : descriptors::failed(errno == EPIPE ? EPIPE : EIO);
}

int standard_close(descriptors::OpenFile)
{
	return 0;
}

// A terminal, or else (a file, a stream of fs) something to read or write
// one byte after the other, as a pipe is: programs buffer more for those
int standard_status(const descriptors::OpenFile number, struct stat *status)
{
	*status = {};
	status->st_mode = (is_terminal(number) ? S_IFCHR : S_IFIFO) | S_IRUSR | S_IWUSR;
	return 0;
}

int standard_access_mode(const descriptors::OpenFile number)
{
	return static_cast<int>(number) == 0 ? O_RDONLY : O_WRONLY;
}

// Output is always ready; the standard input when its terminal has
// something (channels::available), always if it is a file
short standard_readiness(const descriptors::OpenFile number, const short events)
{
	if (static_cast<int>(number) != 0) {
		return static_cast<short>(events & POLLOUT);
	}
	const auto available = channels::available(channels::IN);
	return static_cast<short>(events & (available == channels::NO_MODES || available != 0 ? POLLIN : 0));
}

ssize_t file_read(const descriptors::OpenFile number, const std::span<char> into)
{
	auto &file = file_of(number);
	if (!file.can_read) {
		return descriptors::failed(EBADF);
	}
	const auto got = fs::read(file.path_view(), file.position, into);
	if (got == fs::FAILED) {
		return descriptors::failed(EIO);
	}
	file.position += got;
	return got;
}

ssize_t file_write(const descriptors::OpenFile number, const std::span<const char> from)
{
	auto &file = file_of(number);
	if (!file.can_write) {
		return descriptors::failed(EBADF);
	}
	if (file.append && !file.is_device) {
		const auto size = fs::size(file.path_view());
		if (size == fs::NO_SIZE) {
			return descriptors::failed(EIO);
		}
		file.position = size;
	}
	if (!file.is_device && !from.empty()) {
		// past the end (lseek, pwrite): the gap reads as zeros, as POSIX has it
		const auto size = fs::size(file.path_view());
		if (size != fs::NO_SIZE && file.position > size) {
			if (const int error = fill_with_zeros(file.path_view(), size, file.position); error != 0) {
				return descriptors::failed(error);
			}
		}
	}
	const auto written = fs::write(file.path_view(), file.position, from);
	if (written == fs::FAILED) {
		return descriptors::failed(EIO);
	}
	if (written == 0 && !from.empty()) {
		return descriptors::failed(ENOSPC);
	}
	file.position += written;
	return written;
}

int fill_with_zeros(const std::string_view path, const std::uint64_t size, const std::uint64_t end)
{
	const char zeros[4096] = {};
	for (std::uint64_t at = size; at < end;) {
		const auto chunk = std::min<std::uint64_t>(sizeof(zeros), end - at);
		const auto written = fs::write(path, at, std::span<const char>{zeros, chunk});
		if (written == fs::FAILED || written == 0) {
			return written == 0 ? ENOSPC : EIO;
		}
		at += written;
	}
	return 0;
}

int file_close(const descriptors::OpenFile number)
{
	auto &file = file_of(number);
	if (file.is_unlinked) {	// unlinked while open: now it goes
		static_cast<void>(fs::remove(file.path_view()));
		file.is_unlinked = false;
	}
	return 0;
}

off_t file_seek(const descriptors::OpenFile number, const off_t offset, const int whence)
{
	auto &file = file_of(number);
	std::int64_t base = 0;
	switch (whence) {
	case SEEK_SET:
		break;
	case SEEK_CUR:
		base = static_cast<std::int64_t>(file.position);
		break;
	case SEEK_END: {
		if (file.is_device) {
			break;	// a device has no end: as from its start
		}
		const auto size = fs::size(file.path_view());
		if (size == fs::NO_SIZE) {
			return descriptors::failed(EIO);
		}
		base = static_cast<std::int64_t>(size);
		break;
	}
	default:
		return descriptors::failed(EINVAL);
	}
	std::int64_t position = 0;
	if (__builtin_add_overflow(base, static_cast<std::int64_t>(offset), &position)) {
		return descriptors::failed(EOVERFLOW);
	}
	if (position < 0) {
		return descriptors::failed(EINVAL);
	}
	file.position = static_cast<std::uint64_t>(position);
	return static_cast<off_t>(position);
}

int file_status(const descriptors::OpenFile number, struct stat *status)
{
	fs::Entry entry;
	const auto path = file_of(number).path_view();
	if (!fs::status(path, entry)) {
		return descriptors::failed(ENOENT);
	}
	return fill_status(entry, path, status);
}

int file_access_mode(const descriptors::OpenFile number)
{
	const auto &file = file_of(number);
	return (file.can_read && file.can_write ? O_RDWR
			: file.can_write	    ? O_WRONLY
						    : O_RDONLY)
		| (file.append ? O_APPEND : 0);
}

// Files never wait
short file_readiness(descriptors::OpenFile, const short events)
{
	return static_cast<short>(events & (POLLIN | POLLOUT));
}

} // namespace qos::posix::files::detail
