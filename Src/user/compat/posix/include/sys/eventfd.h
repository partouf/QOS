// QOS: Linux's <sys/eventfd.h>, which picolibc doesn't have (libposix,
// Src/user/compat/posix/events/eventfd.cpp): a descriptor that is a
// counter, for waking a wait (poll, epoll) from the same program
#ifndef QOS_SYS_EVENTFD_H
#define QOS_SYS_EVENTFD_H

#include <fcntl.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EFD_SEMAPHORE 1
#define EFD_CLOEXEC O_CLOEXEC
#define EFD_NONBLOCK O_NONBLOCK

typedef uint64_t eventfd_t;

/* read: 8 bytes, the count (EFD_SEMAPHORE: 1), which then is 0 (one less);
   write: 8 bytes added to it. With a count of 0 a read fails with EAGAIN,
   also without EFD_NONBLOCK (no other thread writes while one waits in
   it: as libposix's pipes in a program) */
int eventfd(unsigned int initval, int flags);
int eventfd_read(int fd, eventfd_t *value);
int eventfd_write(int fd, eventfd_t value);

#ifdef __cplusplus
}
#endif

#endif
