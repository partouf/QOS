// QOS: picolibc's <sys/resource.h> and prlimit (Linux's, which picolibc
// doesn't have; libposix, Src/user/compat/posix/process/resource.cpp). Found ahead of
// picolibc's (Src/user/compat/posix/include comes first), which it includes.
#include_next <sys/resource.h>

#ifndef QOS_SYS_RESOURCE_H
#define QOS_SYS_RESOURCE_H

#include <sys/types.h>

#ifndef RLIMIT_NPROC
#define RLIMIT_NPROC 7	/* running programs of one family: fork */
#endif
#ifndef RLIMIT_NTHR
#define RLIMIT_NTHR 8	/* threads a program runs at once (NetBSD's name) */
#endif

_BEGIN_STD_C

// The limit of resource of the program pid (0: the caller) into
// *old_limit, then set to *new_limit; either may be NULL
int prlimit(pid_t pid, int resource, const struct rlimit *new_limit, struct rlimit *old_limit);

_END_STD_C

#endif
