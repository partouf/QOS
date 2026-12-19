// QOS: picolibc's <sys/mman.h> and memfd_create (Linux's, which picolibc
// doesn't have; libposix, Src/user/compat/posix/shared_memory.cpp: memory
// shared with other programs). Found ahead of picolibc's
// (Src/user/compat/posix/include comes first), which it includes.
#include_next <sys/mman.h>

#ifndef QOS_SYS_MMAN_H
#define QOS_SYS_MMAN_H

#define MFD_CLOEXEC 0x0001U
#define MFD_ALLOW_SEALING 0x0002U	/* accepted; QOS has no seals */

_BEGIN_STD_C

// A descriptor for new memory with no name, empty until ftruncate or
// write; mmap(MAP_SHARED) of it is shared with every program it is passed
// to (SCM_RIGHTS)
int memfd_create(const char *name, unsigned int flags);

_END_STD_C

#endif
