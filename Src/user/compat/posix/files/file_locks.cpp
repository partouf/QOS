// fcntl's locks, flock and lockf (file_locks.h) on fs's lock table. A
// waiting call waits in fs (fs::wait_for_lock), woken whenever a lock on
// the file is let go of; the program's mailbox isn't touched.
#include "files/file_locks.h"

#include "descriptors.h"
#include "files/files.h"

#include "qos/modules/fs.h"
#include "qos/modules/sockets.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cstdint>
#include <optional>
#include <string_view>

namespace qos::posix::files::locks::detail {

namespace descriptors = qos::posix::descriptors;

constexpr std::uint64_t POSIX_OWNER = 0;	// fcntl's and lockf's: the program's
constexpr std::uint64_t OPEN_FILE_OWNERS = std::uint64_t{1} << 32;	// flock's: plus the open file's number

std::uint64_t owner_of(const descriptors::OpenFile file)
{
	return OPEN_FILE_OWNERS + descriptors::index_of(file);
}

// A descriptor of the program's fcntl locks' file goes: they go (POSIX);
// its open file's flock locks with the last one
void closing(const descriptors::OpenFile file, const bool is_last)
{
	if (descriptors::operations_of(file) != &FILE_OPERATIONS) {
		return;
	}
	const auto path = place_of(file).path;
	static_cast<void>(fs::release_locks(path, POSIX_OWNER));
	if (is_last) {
		static_cast<void>(fs::release_locks(path, owner_of(file)));
	}
}

// The file fd leads to, if it is one on fs that can be locked; nothing
// with errno set otherwise
std::optional<descriptors::OpenFile> lockable(const int fd)
{
	const auto file = descriptors::open_file_of(fd);
	const auto *const operations = descriptors::operations_of(file);
	if (operations == nullptr) {
		descriptors::failed(EBADF);
		return std::nullopt;
	}
	if (operations != &FILE_OPERATIONS || place_of(file).is_device) {
		descriptors::failed(EINVAL);
		return std::nullopt;
	}
	descriptors::on_closing(closing);
	return file;
}

// request taken (or let go of) on path; with is_waiting while another
// owner's lock is in the way, for as long as it takes
fs::LockResult take(const std::string_view path, const fs::LockRequest &request, const bool is_waiting, fs::LockAnswer &answer)
{
	return is_waiting ? fs::wait_for_lock(path, request, answer, ::sockets::NO_TIME_LIMIT) : fs::lock(path, request, answer);
}

// errno for a refusal of fs::lock
int failed(const fs::LockResult result, const int busy)
{
	switch (result) {
	case fs::LockResult::BUSY:
		return descriptors::failed(busy);
	case fs::LockResult::BAD_REQUEST:
		return descriptors::failed(EOVERFLOW);
	default:
		return descriptors::failed(EINVAL);
	}
}

// The range of lock as fs takes it (absolute, the length not negative);
// nothing with errno set if it can't be one
std::optional<fs::LockRequest> request_of(const descriptors::OpenFile file, const struct flock &lock)
{
	const auto place = place_of(file);
	std::int64_t base = 0;
	switch (lock.l_whence) {
	case SEEK_SET:
		break;
	case SEEK_CUR:
		base = static_cast<std::int64_t>(place.position);
		break;
	case SEEK_END: {
		const auto size = fs::size(place.path);
		if (size == fs::NO_SIZE) {
			descriptors::failed(EIO);
			return std::nullopt;
		}
		base = static_cast<std::int64_t>(size);
		break;
	}
	default:
		descriptors::failed(EINVAL);
		return std::nullopt;
	}
	std::int64_t start = 0;
	std::int64_t length = lock.l_len;
	if (__builtin_add_overflow(base, static_cast<std::int64_t>(lock.l_start), &start)) {
		descriptors::failed(EOVERFLOW);
		return std::nullopt;
	}
	if (length < 0) {	// the bytes before start
		start += length;
		length = -length;
	}
	if (start < 0) {
		descriptors::failed(EINVAL);
		return std::nullopt;
	}
	fs::LockRequest request{};
	request.owner = POSIX_OWNER;
	request.start = static_cast<std::uint64_t>(start);
	request.length = static_cast<std::uint64_t>(length);	// 0: fs::TO_THE_END, as POSIX's
	switch (lock.l_type) {
	case F_RDLCK:
		request.kind = fs::LockKind::SHARED;
		break;
	case F_WRLCK:
		request.kind = fs::LockKind::EXCLUSIVE;
		break;
	case F_UNLCK:
		request.kind = fs::LockKind::UNLOCK;
		break;
	default:
		descriptors::failed(EINVAL);
		return std::nullopt;
	}
	return request;
}

// F_GETLK: lock describes the first lock in the way, or l_type F_UNLCK
int test(const descriptors::OpenFile file, const fs::LockRequest &request, struct flock &lock)
{
	if (request.kind == fs::LockKind::UNLOCK) {
		return descriptors::failed(EINVAL);
	}
	fs::LockAnswer answer{};
	const auto result = fs::test_lock(place_of(file).path, request, answer);
	if (result == fs::LockResult::DONE) {
		lock.l_type = F_UNLCK;
		return 0;
	}
	if (result != fs::LockResult::BUSY) {
		return failed(result, EINVAL);
	}
	lock.l_type = answer.kind == fs::LockKind::EXCLUSIVE ? F_WRLCK : F_RDLCK;
	lock.l_whence = SEEK_SET;
	lock.l_start = static_cast<off_t>(answer.start);
	lock.l_len = static_cast<off_t>(answer.length);	// 0: to the end
	lock.l_pid = static_cast<short>(answer.program);
	return 0;
}

} // namespace qos::posix::files::locks::detail

namespace qos::posix::files::locks {

int control(const int fd, const int request, struct flock *const lock)
{
	namespace descriptors = qos::posix::descriptors;
	if (lock == nullptr) {
		return descriptors::failed(EFAULT);
	}
	const auto file = detail::lockable(fd);
	if (!file) {
		return -1;
	}
	const auto wanted = detail::request_of(*file, *lock);
	if (!wanted) {
		return -1;
	}
	if (request == F_GETLK) {
		return detail::test(*file, *wanted, *lock);
	}
	const int mode = descriptors::operations_of(*file)->access_mode(*file) & O_ACCMODE;
	if ((wanted->kind == fs::LockKind::SHARED && mode == O_WRONLY) || (wanted->kind == fs::LockKind::EXCLUSIVE && mode == O_RDONLY)) {
		return descriptors::failed(EBADF);
	}
	fs::LockAnswer answer{};
	const auto result = detail::take(place_of(*file).path, *wanted, request == F_SETLKW, answer);
	return result == fs::LockResult::DONE ? 0 : detail::failed(result, request == F_SETLKW ? ENOLCK : EAGAIN);
}

int whole_file(const int fd, const int operation)
{
	namespace descriptors = qos::posix::descriptors;
	fs::LockRequest request{};
	switch (operation & ~LOCK_NB) {
	case LOCK_SH:
		request.kind = fs::LockKind::SHARED;
		break;
	case LOCK_EX:
		request.kind = fs::LockKind::EXCLUSIVE;
		break;
	case LOCK_UN:
		request.kind = fs::LockKind::UNLOCK;
		break;
	default:
		return descriptors::failed(EINVAL);
	}
	const auto file = detail::lockable(fd);
	if (!file) {
		return -1;
	}
	request.owner = detail::owner_of(*file);
	request.start = 0;
	request.length = fs::TO_THE_END;
	fs::LockAnswer answer{};
	const auto result = detail::take(place_of(*file).path, request, (operation & LOCK_NB) == 0, answer);
	return result == fs::LockResult::DONE ? 0 : detail::failed(result, (operation & LOCK_NB) != 0 ? EWOULDBLOCK : ENOLCK);
}

} // namespace qos::posix::files::locks

// lockf: fcntl's locks, exclusive, from the current position for length
// bytes (0: to the end; negative: the ones before it)
int lockf(const int fd, const int command, const off_t length)
{
	struct flock lock{};
	lock.l_type = F_WRLCK;
	lock.l_whence = SEEK_CUR;
	lock.l_start = 0;
	lock.l_len = length;
	switch (command) {
	case F_LOCK:
		return fcntl(fd, F_SETLKW, &lock);
	case F_TLOCK:
		return fcntl(fd, F_SETLK, &lock);
	case F_ULOCK:
		lock.l_type = F_UNLCK;
		return fcntl(fd, F_SETLK, &lock);
	case F_TEST:
		if (fcntl(fd, F_GETLK, &lock) != 0) {
			return -1;
		}
		return lock.l_type == F_UNLCK ? 0 : qos::posix::descriptors::failed(EACCES);
	default:
		return qos::posix::descriptors::failed(EINVAL);
	}
}
