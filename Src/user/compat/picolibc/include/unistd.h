// QOS: picolibc's <unistd.h>, plus the processor counts for sysconf, which
// picolibc dropped (sysconf is libposix's: Src/user/compat/posix/process.cpp),
// and _POSIX_VDISABLE (a terminal control character switched off), which
// picolibc lacks.
// Numbers well past picolibc's own _SC_ names (0 to 137 now), so the two
// can't meet.
#include_next <unistd.h>

#ifndef _SC_NPROCESSORS_CONF
#define _SC_NPROCESSORS_CONF 1000
#define _SC_NPROCESSORS_ONLN 1001
#endif

#ifndef _POSIX_VDISABLE
#define _POSIX_VDISABLE '\0'
#endif
