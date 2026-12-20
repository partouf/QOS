// QOS: Linux's <sys/epoll.h>, which picolibc doesn't have (libposix,
// Src/user/compat/posix/events/epoll.cpp): watching many descriptors with
// one, Linux's values and layout (bin/linux passes a Linux program's calls
// on unchanged)
#ifndef QOS_SYS_EPOLL_H
#define QOS_SYS_EPOLL_H

#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EPOLL_CLOEXEC O_CLOEXEC

#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define EPOLL_CTL_MOD 3

#define EPOLLIN 0x001
#define EPOLLPRI 0x002
#define EPOLLOUT 0x004
#define EPOLLERR 0x008
#define EPOLLHUP 0x010
#define EPOLLRDNORM 0x040
#define EPOLLRDBAND 0x080
#define EPOLLWRNORM 0x100
#define EPOLLWRBAND 0x200
#define EPOLLMSG 0x400
#define EPOLLRDHUP 0x2000
#define EPOLLEXCLUSIVE (1U << 28)	/* accepted, nothing more: no other program waits on it */
#define EPOLLWAKEUP (1U << 29)		/* accepted, nothing more */
#define EPOLLONESHOT (1U << 30)		/* reported once, then off until EPOLL_CTL_MOD */
#define EPOLLET (1U << 31)		/* edge-triggered: see epoll_wait */

typedef union epoll_data {
	void *ptr;
	int fd;
	uint32_t u32;
	uint64_t u64;
} epoll_data_t;

/* Packed, as Linux has it on x86-64 (12 bytes; on i386 the same anyway) */
struct epoll_event {
	uint32_t events;
	epoll_data_t data;
} __attribute__((packed));

int epoll_create(int size);
int epoll_create1(int flags);
int epoll_ctl(int epfd, int op, int fd, struct epoll_event *event);

/* At most maxevents of the descriptors watched that are ready, waiting
   for one up to timeout milliseconds (-1: for good). Readiness as poll
   sees it. EPOLLET: a descriptor reported is left out while it stays
   ready, until the program read or wrote it (read, write, readv, writev)
   or it was seen not ready; then it is reported when ready (Linux reports
   every new arrival: here what arrives before the program took what was
   there isn't one). The signal mask of epoll_pwait isn't looked at. */
int epoll_wait(int epfd, struct epoll_event *events, int maxevents, int timeout);
int epoll_pwait(int epfd, struct epoll_event *events, int maxevents, int timeout, const sigset_t *sigmask);
int epoll_pwait2(int epfd, struct epoll_event *events, int maxevents, const struct timespec *timeout,
	const sigset_t *sigmask);

#ifdef __cplusplus
}
#endif

#endif
