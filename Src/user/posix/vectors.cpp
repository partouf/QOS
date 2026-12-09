// Several buffers in one call (readv, writev) and transfers at a position
// that leave the descriptor's own where it was (pread, pwrite, preadv,
// pwritev), on the descriptor table's read, write and lseek
// (descriptors.cpp): one buffer after the other, stopping at the first
// short transfer. The positioned ones move the position there and back:
// programs have one thread, so nothing sees it in between.
#include "descriptors.h"

#include <errno.h>
#include <limits.h>
#include <sys/uio.h>
#include <unistd.h>

#include <cstddef>

namespace qos::posix::vectors::detail {

// count buffers of vector, each at most what ssize_t can count in all
bool is_valid(const struct iovec *vector, const int count)
{
	if (count < 0 || count > IOV_MAX || (count > 0 && vector == nullptr)) {
		return false;
	}
	std::size_t total = 0;
	for (int i = 0; i < count; ++i) {
		if (vector[i].iov_len > static_cast<std::size_t>(SSIZE_MAX) - total) {
			return false;
		}
		total += vector[i].iov_len;
	}
	return true;
}

// Every buffer of vector read into (is_write false) or written from, in
// order; the bytes done, or -1 if the first transfer failed
ssize_t transfer(const int fd, const struct iovec *vector, const int count, const bool is_write)
{
	if (!is_valid(vector, count)) {
		return qos::posix::descriptors::failed(EINVAL);
	}
	ssize_t total = 0;
	for (int i = 0; i < count; ++i) {
		const auto done = is_write ? write(fd, vector[i].iov_base, vector[i].iov_len)
					   : read(fd, vector[i].iov_base, vector[i].iov_len);
		if (done < 0) {
			return total > 0 ? total : -1;
		}
		total += done;
		if (static_cast<std::size_t>(done) < vector[i].iov_len) {
			break;
		}
	}
	return total;
}

// transfer at offset, the position put back afterwards (ESPIPE where
// there is none: sockets, the standard streams)
ssize_t transfer_at(const int fd, const struct iovec *vector, const int count, const off_t offset, const bool is_write)
{
	if (offset < 0) {
		return qos::posix::descriptors::failed(EINVAL);
	}
	const off_t position = lseek(fd, 0, SEEK_CUR);
	if (position < 0 || lseek(fd, offset, SEEK_SET) < 0) {
		return -1;
	}
	const auto done = transfer(fd, vector, count, is_write);
	const int error = errno;
	static_cast<void>(lseek(fd, position, SEEK_SET));
	errno = error;
	return done;
}

} // namespace qos::posix::vectors::detail

ssize_t readv(const int fd, const struct iovec *vector, const int count)
{
	return qos::posix::vectors::detail::transfer(fd, vector, count, false);
}

ssize_t writev(const int fd, const struct iovec *vector, const int count)
{
	return qos::posix::vectors::detail::transfer(fd, vector, count, true);
}

ssize_t preadv(const int fd, const struct iovec *vector, const int count, const off_t offset)
{
	return qos::posix::vectors::detail::transfer_at(fd, vector, count, offset, false);
}

ssize_t pwritev(const int fd, const struct iovec *vector, const int count, const off_t offset)
{
	return qos::posix::vectors::detail::transfer_at(fd, vector, count, offset, true);
}

ssize_t pread(const int fd, void *buffer, const size_t size, const off_t offset)
{
	const struct iovec one{buffer, size};
	return qos::posix::vectors::detail::transfer_at(fd, &one, 1, offset, false);
}

ssize_t pwrite(const int fd, const void *data, const size_t size, const off_t offset)
{
	const struct iovec one{const_cast<void *>(data), size};
	return qos::posix::vectors::detail::transfer_at(fd, &one, 1, offset, true);
}
