// QOS: <sys/uio.h> (picolibc has none): reading and writing several
// buffers in one call, and at a position without moving the file's
// (libposix, Src/user/compat/posix/files/vectors.cpp)
#ifndef QOS_SYS_UIO_H
#define QOS_SYS_UIO_H

#include <sys/cdefs.h>
#include <sys/types.h>

_BEGIN_STD_C

struct iovec {
	void *iov_base;
	size_t iov_len;
};

#define IOV_MAX 1024

ssize_t readv(int fd, const struct iovec *vector, int count);
ssize_t writev(int fd, const struct iovec *vector, int count);
ssize_t preadv(int fd, const struct iovec *vector, int count, off_t offset);
ssize_t pwritev(int fd, const struct iovec *vector, int count, off_t offset);

_END_STD_C

#endif
