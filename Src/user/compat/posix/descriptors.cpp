// The descriptor table (see descriptors.h) and the calls that only
// dispatch on it: read, write, close, lseek, isatty, fstat, fcntl, dup,
// dup2, fsync, flock, fchown.
#include "descriptors.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "files/files.h"
#include "threads/waiting.h"
#include "qos/abi/limits.h"

#include <array>
#include <cstdint>
#include <span>

namespace qos::posix::descriptors::detail {

static_assert(qos::limits::DEFAULTS.open_files.current == DESCRIPTOR_COUNT);

struct Entry {
	const Operations *operations;	// nullptr: free
	int descriptors;		// how many lead to it; 0 with operations: being closed
	bool is_nonblocking;
	std::uint32_t uses = 0;		// reads and writes through read and write (uses_of)
};

constinit Entry open_files[DESCRIPTOR_COUNT] = {
	{&qos::posix::files::STANDARD_OPERATIONS, 1, false},
	{&qos::posix::files::STANDARD_OPERATIONS, 1, false},
	{&qos::posix::files::STANDARD_OPERATIONS, 1, false},
};

// By descriptor
constinit std::array<OpenFile, DESCRIPTOR_COUNT> leads_to = [] {
	std::array<OpenFile, DESCRIPTOR_COUNT> all;
	all.fill(OpenFile::NONE);
	for (int fd = 0; fd < STANDARD_COUNT; ++fd) {
		all[static_cast<std::size_t>(fd)] = static_cast<OpenFile>(fd);
	}
	return all;
}();

// Around changes of the two (threads that open and close at the same
// time), never around what a kind does
constinit std::uint32_t lock_word = 0;
class Lock {
public:
	Lock() { waiting::lock(lock_word); }
	~Lock() { waiting::unlock(lock_word); }
	Lock(const Lock &) = delete;
	Lock &operator=(const Lock &) = delete;
};

bool is_valid(const int fd)
{
	return fd >= 0 && fd < DESCRIPTOR_COUNT;
}

OpenFile &slot_of(const int fd) { return leads_to[static_cast<std::size_t>(fd)]; }

// The lowest free descriptor from first on, -1 if none (Lock held)
int free_descriptor(const int first)
{
	for (int fd = first; fd < DESCRIPTOR_COUNT; ++fd) {
		if (slot_of(fd) == OpenFile::NONE) {
			return fd;
		}
	}
	return -1;
}

// fd no longer leads to file (Lock held): whether it was the last, so that
// end() must follow once the lock is gone
bool leaves(const OpenFile file) { return --open_files[index_of(file)].descriptors == 0; }

int end(const OpenFile file)
{
	const int result = open_files[index_of(file)].operations->close(file);
	const Lock lock;
	open_files[index_of(file)] = {};	// also when closing failed, as on Linux
	return result;
}

// A copy of fd at the lowest free descriptor from first on
int duplicate(const int fd, const int first)
{
	const Lock lock;
	if (!is_valid(fd) || slot_of(fd) == OpenFile::NONE) {
		return failed(EBADF);
	}
	if (first < 0 || first >= DESCRIPTOR_COUNT) {
		return failed(EINVAL);
	}
	const int copy = free_descriptor(first);
	if (copy == -1) {
		return failed(EMFILE);
	}
	slot_of(copy) = slot_of(fd);
	++open_files[index_of(slot_of(fd))].descriptors;
	return copy;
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
	const detail::Lock lock;
	const int fd = detail::free_descriptor(0);
	if (fd != -1) {
		for (int file = STANDARD_COUNT; file < DESCRIPTOR_COUNT; ++file) {
			if (detail::open_files[file].operations == nullptr) {
				detail::open_files[file] = {&operations, 1, false};
				detail::slot_of(fd) = static_cast<OpenFile>(file);
				return fd;
			}
		}
	}
	return failed(EMFILE);
}

void release(const int fd)
{
	const detail::Lock lock;
	detail::open_files[index_of(detail::slot_of(fd))] = {};
	detail::slot_of(fd) = OpenFile::NONE;
}

OpenFile open_file_of(const int fd)
{
	return detail::is_valid(fd) ? detail::slot_of(fd) : OpenFile::NONE;
}

const Operations *operations_of(const OpenFile file)
{
	return file != OpenFile::NONE ? detail::open_files[index_of(file)].operations : nullptr;
}

const Operations *operations_of(const int fd)
{
	return operations_of(open_file_of(fd));
}

std::uint32_t uses_of(const OpenFile file)
{
	return file != OpenFile::NONE ? detail::open_files[index_of(file)].uses : 0;
}

bool is_nonblocking(const OpenFile file)
{
	return file != OpenFile::NONE && detail::open_files[index_of(file)].is_nonblocking;
}

void set_nonblocking(const OpenFile file, const bool is_nonblocking)
{
	if (file != OpenFile::NONE) {
		detail::open_files[index_of(file)].is_nonblocking = is_nonblocking;
	}
}

} // namespace qos::posix::descriptors

ssize_t read(const int fd, void *data, const size_t count)
{
	namespace descriptors = qos::posix::descriptors;
	const auto file = descriptors::open_file_of(fd);
	const auto *operations = descriptors::operations_of(file);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	++descriptors::detail::open_files[descriptors::index_of(file)].uses;
	return operations->read(file, std::span<char>{static_cast<char *>(data), count});
}

ssize_t write(const int fd, const void *data, const size_t count)
{
	namespace descriptors = qos::posix::descriptors;
	const auto file = descriptors::open_file_of(fd);
	const auto *operations = descriptors::operations_of(file);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	++descriptors::detail::open_files[descriptors::index_of(file)].uses;
	return operations->write(file, std::span<const char>{static_cast<const char *>(data), count});
}

int close(const int fd)
{
	namespace descriptors = qos::posix::descriptors;
	namespace detail = qos::posix::descriptors::detail;
	auto file = descriptors::OpenFile::NONE;
	bool was_last = false;
	{
		const detail::Lock lock;
		file = descriptors::open_file_of(fd);
		if (file == descriptors::OpenFile::NONE) {
			return descriptors::failed(EBADF);
		}
		detail::slot_of(fd) = descriptors::OpenFile::NONE;
		was_last = detail::leaves(file);
	}
	return was_last ? detail::end(file) : 0;
}

off_t lseek(const int fd, const off_t offset, const int whence)
{
	namespace descriptors = qos::posix::descriptors;
	const auto file = descriptors::open_file_of(fd);
	const auto *operations = descriptors::operations_of(file);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	if (operations->seek == nullptr) {
		return descriptors::failed(ESPIPE);
	}
	return operations->seek(file, offset, whence);
}

int isatty(const int fd)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations == nullptr || operations->is_terminal == nullptr || !operations->is_terminal(descriptors::open_file_of(fd))) {
		descriptors::failed(operations == nullptr ? EBADF : ENOTTY);
		return 0;
	}
	return 1;
}

int fstat(const int fd, struct stat *status)
{
	namespace descriptors = qos::posix::descriptors;
	const auto file = descriptors::open_file_of(fd);
	const auto *operations = descriptors::operations_of(file);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	if (status == nullptr) {
		return descriptors::failed(EFAULT);
	}
	return operations->status(file, status);
}

// F_GETFL / F_SETFL (O_NONBLOCK kept: sockets honour it, files and the
// standard streams never block anyway; O_APPEND can't be changed) and
// F_GETFD / F_SETFD (no exec, so FD_CLOEXEC is accepted and ignored)
int fcntl(const int fd, const int request, ...)
{
	namespace descriptors = qos::posix::descriptors;
	const auto file = descriptors::open_file_of(fd);
	const auto *operations = descriptors::operations_of(file);
	if (operations == nullptr) {
		return descriptors::failed(EBADF);
	}
	switch (request) {
	case F_GETFL:
		return operations->access_mode(file) | (descriptors::is_nonblocking(file) ? O_NONBLOCK : 0);
	case F_SETFL: {
		va_list arguments;
		va_start(arguments, request);
		const int flags = va_arg(arguments, int);
		va_end(arguments);
		descriptors::set_nonblocking(file, (flags & O_NONBLOCK) != 0);
		return 0;
	}
	case F_GETFD:
	case F_SETFD:
		return 0;
	case F_DUPFD:
	case F_DUPFD_CLOEXEC: {
		va_list arguments;
		va_start(arguments, request);
		const int first = va_arg(arguments, int);
		va_end(arguments);
		return descriptors::detail::duplicate(fd, first);
	}
	default:
		return descriptors::failed(EINVAL);
	}
}

// target leads to fd's open file from now on; what it led to before is
// closed if that was its last descriptor
int dup2(const int fd, const int target)
{
	namespace descriptors = qos::posix::descriptors;
	namespace detail = qos::posix::descriptors::detail;
	auto before = descriptors::OpenFile::NONE;
	bool was_last = false;
	{
		const detail::Lock lock;
		const auto file = descriptors::open_file_of(fd);
		if (file == descriptors::OpenFile::NONE || !detail::is_valid(target)) {
			return descriptors::failed(EBADF);
		}
		if (fd == target) {
			return target;
		}
		before = detail::slot_of(target);
		was_last = before != descriptors::OpenFile::NONE && detail::leaves(before);
		detail::slot_of(target) = file;
		++detail::open_files[descriptors::index_of(file)].descriptors;
	}
	if (was_last) {
		detail::end(before);	// its error is lost, as on Linux
	}
	return target;
}

// fs writes through: when fs::write returns, the data is on the medium
int fsync(const int fd)
{
	namespace descriptors = qos::posix::descriptors;
	return descriptors::operations_of(fd) == nullptr ? descriptors::failed(EBADF) : 0;
}

// No locks between programs yet: ENOSYS
int flock(int, int)
{
	return qos::posix::descriptors::failed(ENOSYS);
}

// QOS's files have an owning group, but no owner to change (fs::Entry::group
// follows the program that made the file)
int fchown(const int fd, uid_t, gid_t)
{
	namespace descriptors = qos::posix::descriptors;
	return descriptors::failed(descriptors::operations_of(fd) == nullptr ? EBADF : EPERM);
}

int dup(const int fd)
{
	return qos::posix::descriptors::detail::duplicate(fd, 0);
}
